// Domain: worker-gate
// @implements SPEC-CC-WORKER-GATE-LISTENER
#include "worker_gate/gate.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <chrono>
#include <exception>

namespace concordia::worker_gate {

using lapilli::Json;
using lapilli::http::Responder;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr double kBurst = 60;
constexpr double kPerSecond = 20;
constexpr std::int64_t kUntilListed = 5'000;	//一覧を受け取るまで、子に待ってもらう間
constexpr std::size_t kMaxId = 64;
constexpr std::chrono::milliseconds kIdle{60'000};	//子は 25 秒ごとに確かめる
constexpr int kReplaced = 4001;
constexpr int kRefused = 4003;

std::optional<std::string> text(const Json& object, const char* name, std::size_t max) {
	const auto it = object.find(name);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	auto out = it->get<std::string>();
	return out.empty() || out.size() > max ? std::nullopt : std::optional(std::move(out));
}
std::optional<std::int64_t> whole(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it != object.end() && it->is_number_integer() ? std::optional(it->get<std::int64_t>()) : std::nullopt;
}

ServerResponse plain(int status, const char* error) {
	auto out = ServerResponse::json(status, lapilli::json::stringify(Json{{"error", error}}));
	lapilli::http::set_header(out.headers, "cache-control", "no-store");
	out.close = true;
	return out;
}

} // namespace

Gate::Gate(Options options, Assignments& assignments, chain::RunRelayService& relay) : options_(std::move(options)), assignments_(assignments), relay_(relay), epoch_(lapilli::crypto::random_hex(16)) {}

Gate::~Gate() { stop(); }

std::uint16_t Gate::start() {
	lapilli::http::ServerOptions server;
	server.port = options_.port;
	server.limits.body_bytes = kMaxFrame;
	server.threads = 2;
	server_ = std::make_unique<lapilli::http::Server>(server, [this](ServerRequest&& request, const Responder& responder) { handle(std::move(request), responder); });
	const auto port = server_->listen();
	server_->start();
	return port;
}

void Gate::stop() {
	if (!server_) return;
	server_->stop();
	server_->wait();
	server_.reset();
}

void Gate::say(const std::string& line) const {
	if (options_.log) options_.log("worker gate: " + line);
}

void Gate::handle(ServerRequest&& request, const Responder& responder) {
	const auto host = request.header("host").value_or("");
	//ブラウザは、別の場所からの要求に必ず Origin を付ける。この口はブラウザを相手にしない
	if (request.header("origin") || host != options_.url.host) {
		(void)responder.send(plain(403, "not_allowed"));
		return;
	}
	const bool known = request.query.empty() && (request.path == kCallPath || request.path == kSocketPath);
	if (!known) {
		(void)responder.send(plain(404, "not_found"));
		return;
	}
	if (request.path == kSocketPath) {
		open_socket(request, responder);
		return;
	}
	if (request.method != "POST") {
		(void)responder.send(plain(405, "method_not_allowed"));
		return;
	}
	auto reply = answer(request.body, false);
	auto response = ServerResponse::text(reply.status, std::move(reply.body), "text/plain; charset=utf-8");
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	if (reply.retry_after_ms > 0) lapilli::http::set_header(response.headers, "retry-after", std::to_string((reply.retry_after_ms + 999) / 1000));
	response.close = reply.node.empty();
	(void)responder.send(std::move(response));
}

void Gate::open_socket(const ServerRequest& request, const Responder& responder) {
	const auto ask = lapilli::crypto::base64url_decode(request.header(kConnectHeader).value_or(""));
	auto reply = ask && request.upgrade ? answer(*ask, true) : unsigned_reply(401, "unauthorized");
	if (!reply.accepted) {
		auto response = ServerResponse::text(reply.status, std::move(reply.body));
		response.close = true;
		(void)responder.send(std::move(response));
		return;
	}
	const auto node = reply.node;
	const std::lock_guard lock(mutex_);
	const auto number = next_line_++;
	const auto same = [this, node, number] {
		const auto found = lines_.find(node);
		return found != lines_.end() && found->second.number == number;
	};
	lapilli::http::WebSocketEvents events;
	events.on_message = [this, node, number](std::string&& message) {
		auto got = answer(message, false);
		lapilli::http::WebSocket socket;
		{
			const std::lock_guard held(mutex_);
			const auto found = lines_.find(node);
			if (found == lines_.end() || found->second.number != number) return;	//もう別の接続に替わった
			socket = found->second.socket;
		}
		//1 本の接続は、開いた機械の物だけ
		if (got.node != node) {
			socket.close(kRefused, "refused");
			return;
		}
		(void)socket.send(std::move(got.body));
	};
	events.on_close = [this, node, same] {
		const std::lock_guard held(mutex_);
		if (same()) lines_.erase(node);
	};
	lapilli::http::WebSocketOptions options;
	options.limits.max_message_bytes = kMaxFrame;
	options.limits.idle_timeout = kIdle;
	auto socket = responder.upgrade(options, std::move(events));
	if (!socket) return;
	auto& line = lines_[node];
	if (line.socket) line.socket.close(kReplaced, "replaced");	//切れたと気付かない前の接続のせいで、つなげない時間を作らない
	line = {.number = number, .key = reply.key, .socket = std::move(socket)};
}

void Gate::recheck() {
	const std::lock_guard lock(mutex_);
	std::erase_if(lines_, [this](auto& entry) {
		if (options_.authority.admits(entry.first, entry.second.key)) return false;
		entry.second.socket.close(kRefused, "refused");
		return true;
	});
}

Gate::Reply Gate::unsigned_reply(int status, const char* error, std::int64_t retry_after_ms) {
	return {.status = status, .body = lapilli::json::stringify(Json{{"error", error}}), .retry_after_ms = retry_after_ms, .node = {}, .key = {}, .accepted = false};
}

Gate::Reply Gate::sealed(int status, const std::string& node, Json body) const {
	body["v"] = 1;
	body["node"] = node;
	body["epoch"] = epoch_;
	body["now"] = options_.now_ms();
	return {.status = status, .body = seal(options_.key, Direction::Answer, kControlName, lapilli::json::stringify(body)), .retry_after_ms = 0, .node = node, .key = {}, .accepted = false};
}

std::string Gate::admit(const std::string& node, const std::string& key, const std::string& id, std::int64_t at, std::int64_t& retry_after_ms) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	auto& traffic = traffic_[node];
	traffic.key = key;
	if (traffic.filled_at == 0) {
		traffic.tokens = kBurst;
		traffic.filled_at = now;
	}
	const auto passed = std::max<std::int64_t>(0, now - traffic.filled_at);
	traffic.tokens = std::min(kBurst, traffic.tokens + (static_cast<double>(passed) * kPerSecond / 1000));
	traffic.filled_at = now;
	if (traffic.tokens < 1) {
		retry_after_ms = 1000;
		return "busy";
	}
	traffic.tokens -= 1;
	//時刻の幅を出た番号は、時刻の確かめで断られるので忘れてよい
	while (!traffic.recent.empty() && traffic.recent.front().first < now - (2 * kMaxSkewMs) - 1000) {
		traffic.ids.erase(traffic.recent.front().second);
		traffic.recent.pop_front();
	}
	if (!traffic.ids.insert(id).second) return "replayed";
	traffic.recent.emplace_back(std::max(now, at), id);
	traffic.seen_at = now;
	return {};
}

Gate::Reply Gate::answer(std::string_view text_in, bool connecting) {
	const auto frame = parse_frame(text_in);
	if (!frame) return unsigned_reply(401, "unauthorized");
	if (!options_.authority.listed()) return unsigned_reply(503, "waiting_for_authority", kUntilListed);
	const auto& node = frame->sender;
	const auto key = key_fingerprint(frame->public_key);
	if (!chain::is_worker_name(node) || !options_.authority.admits(node, key) || !opens(*frame, Direction::Ask)) return unsigned_reply(401, "unauthorized");
	const auto parsed = lapilli::json::try_parse(frame->payload);
	const auto ask = parsed && parsed->is_object() ? *parsed : Json::object();
	const auto id = text(ask, "id", kMaxId);
	const auto refuse = [&](int status, const std::string& why) {
		auto out = sealed(status, node, Json{{"id", id.value_or("")}, {"refused", why}});
		return out;
	};
	const auto at = whole(ask, "at");
	const auto call = text(ask, "call", 16);
	if (whole(ask, "v") != 1 || !id || !at || !call || (*call == "connect") != connecting) return refuse(400, "bad_request");
	//起動の印が違えば、使い回しの控えが無い時の要求かもしれない。何もしていないので、子は新しい印で送り直してよい
	if (text(ask, "epoch", kMaxId) != epoch_) return refuse(409, "stale_epoch");
	const auto now = options_.now_ms();
	if (*at < now - kMaxSkewMs || *at > now + kMaxSkewMs) return refuse(409, "clock");
	std::int64_t retry_after = 0;
	if (const auto why = admit(node, key, *id, *at, retry_after); !why.empty()) {
		auto out = why == "busy" ? sealed(429, node, Json{{"id", *id}, {"refused", why}, {"retryAfterMs", retry_after}}) : refuse(409, why);
		out.retry_after_ms = retry_after;
		return out;
	}
	auto out = serve(node, ask);
	out.key = key;
	out.accepted = true;
	return out;
}

Gate::Reply Gate::serve(const std::string& node, const Json& ask) {
	const auto id = ask.at("id").get<std::string>();
	const auto call = ask.at("call").get<std::string>();
	const auto said = [&](int status, const std::string& body) { return sealed(200, node, Json{{"id", id}, {"status", status}, {"body", body}}); };
	if (call == "hello" || call == "connect") return said(200, "{}");
	const auto kind = call == "launcher" ? std::optional(chain::RelayCall::Launcher)
		: call == "attempt"			 ? std::optional(chain::RelayCall::Attempt)
		: call == "state"			 ? std::optional(chain::RelayCall::State)
		: call == "harness"			 ? std::optional(chain::RelayCall::Harness)
									 : std::nullopt;
	if (!kind) return said(400, R"({"error":"invalid_body"})");
	if (!options_.authority.allows(node, chain::scope_of(*kind))) return said(403, R"({"error":"scope_missing"})");
	const auto params = ask.find("params");
	const auto answer = relay_.answer(*kind, node, params == ask.end() ? Json() : *params);
	auto body = lapilli::json::stringify(answer.body);
	//予約の問い合わせで、前と同じ中身なら、中身を送らない
	const auto known = text(ask, "known", 64);
	if (known && answer.status == 200 && *known == lapilli::crypto::sha256_hex(body)) return said(304, "");
	return said(answer.status, body);
}

Json Gate::workers() {
	auto out = assignments_.view();
	const std::lock_guard lock(mutex_);
	for (auto& row : out) {
		const auto name = row.at("service").get<std::string>();
		const auto seen = traffic_.find(name);
		row["invitation"] = encode_invitation({.url = options_.url.base, .worker = name, .control_key = options_.key.public_key()});
		row["keySha256"] = seen == traffic_.end() || seen->second.key.empty() ? Json(nullptr) : Json(seen->second.key);
		row["connected"] = lines_.contains(name);
		row["lastSeenAt"] = seen == traffic_.end() || seen->second.seen_at == 0 ? Json(nullptr) : Json(shared::format_iso_ms(seen->second.seen_at));
	}
	return out;
}

} // namespace concordia::worker_gate
