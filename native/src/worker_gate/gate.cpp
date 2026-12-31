// Domain: worker-gate
// @implements SPEC-CC-WORKER-GATE-LISTENER
#include "worker_gate/gate.hpp"

#include "shared/iso_time.hpp"
#include "chain/run_relay_contract.hpp"
#include <lapilli/text.hpp>

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <chrono>

namespace concordia::worker_gate {

using lapilli::Json;
using lapilli::http::Responder;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr double kBurst = 60;
constexpr double kPerSecond = 20;
constexpr std::int64_t kWaitMs = 1000;
constexpr std::size_t kMaxId = 64;
constexpr std::chrono::milliseconds kIdle{60'000};	//子は 25 秒ごとに確かめる
constexpr int kReplaced = 4001;
constexpr int kRefused = 4003;

std::string text(const Json& object, const char* name, std::size_t max) {
	const auto it = object.find(name);
	if (it == object.end() || !it->is_string()) return {};
	auto out = it->get<std::string>();
	return out.size() > max ? std::string() : out;
}

ServerResponse plain(int status, const char* error) {
	auto out = ServerResponse::json(status, lapilli::json::stringify(Json{{"error", error}}));
	lapilli::http::set_header(out.headers, "cache-control", "no-store");
	out.close = true;
	return out;
}

} // namespace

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
	const auto name = request.header(kWorkerHeader).value_or("");
	const auto count = [&](std::string_view key) {
		return std::ranges::count_if(request.headers, [&](const auto& pair) { return lapilli::text::ascii_lower(pair.first) == key; });
	};
	if (count("authorization") != 1 || count(kWorkerHeader) > 1 || count("host") != 1) {
		(void)responder.send(plain(401, "unauthorized"));
		return;
	}
	const bool named = chain::is_worker_name(name);
	const bool socket = request.path == kSocketPath || (named && request.path == worker_path(name, true));
	const bool call = request.path == kCallPath || (named && request.path == worker_path(name, false));
	if (!request.query.empty() || (!call && !socket)) {
		(void)responder.send(plain(404, "not_found"));
		return;
	}
	if (socket ? !request.upgrade : request.method != "POST") {
		(void)responder.send(plain(405, "method_not_allowed"));
		return;
	}
	const auto token = read_bearer(request.header("authorization"));
	const auto holder = token ? tokens_.open(*token) : std::nullopt;
	if (!holder) {
		(void)responder.send(plain(401, "unauthorized"));
		return;
	}
	//別の機械のトークンを置いた取り違え。持ち主の側なので、理由を返してよい
	if (request.header(kWorkerHeader) != std::optional(holder->worker)) {
		(void)responder.send(plain(403, "wrong_worker"));
		return;
	}
	if (socket) {
		open_socket(*holder, responder);
		return;
	}
	auto response = ServerResponse::json(200, answer(holder->worker, request.body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	(void)responder.send(std::move(response));
}

void Gate::open_socket(const Tokens::Holder& holder, const Responder& responder) {
	const auto& worker = holder.worker;
	const std::lock_guard lock(mutex_);
	const auto number = next_line_++;
	const auto same = [this, worker, number] {
		const auto found = lines_.find(worker);
		return found != lines_.end() && found->second.number == number;
	};
	lapilli::http::WebSocketEvents events;
	events.on_message = [this, worker, id = holder.id, same](std::string&& message) {
		//取り消しは recheck が切る。期限は、来た要求ごとに見る
		const bool good = tokens_.live(id);
		auto said = good ? answer(worker, message) : std::string();
		lapilli::http::WebSocket socket;
		{
			const std::lock_guard held(mutex_);
			if (!same()) return;	//もう別の接続に替わった
			socket = lines_.find(worker)->second.socket;
		}
		if (good) (void)socket.send(std::move(said));
		else socket.close(kRefused, "refused");
	};
	events.on_close = [this, worker, same] {
		const std::lock_guard held(mutex_);
		if (same()) lines_.erase(worker);
	};
	lapilli::http::WebSocketOptions options;
	options.limits.max_message_bytes = kMaxFrame;
	options.limits.idle_timeout = kIdle;
	auto socket = responder.upgrade(options, std::move(events));
	if (!socket) return;
	auto& line = lines_[worker];
	if (line.socket) line.socket.close(kReplaced, "replaced");	//切れたと気付かない前の接続のせいで、つなげない時間を作らない
	line = {.number = number, .token_id = holder.id, .socket = std::move(socket)};
	say(worker + " is connected");
}

void Gate::recheck() {
	const std::lock_guard lock(mutex_);
	std::erase_if(lines_, [this](auto& entry) {
		if (tokens_.live(entry.second.token_id)) return false;
		entry.second.socket.close(kRefused, "refused");
		return true;
	});
}

std::int64_t Gate::throttled(const std::string& worker) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	auto& traffic = traffic_[worker];
	if (traffic.filled_at == 0) traffic.left = kBurst;
	else traffic.left = std::min(kBurst, traffic.left + (static_cast<double>(std::max<std::int64_t>(0, now - traffic.filled_at)) * kPerSecond / 1000));
	traffic.filled_at = now;
	traffic.seen_at = now;
	if (traffic.left < 1) return kWaitMs;
	traffic.left -= 1;
	return 0;
}

std::string Gate::answer(const std::string& worker, std::string_view text_in) {
	const auto parsed = lapilli::json::try_parse(text_in);
	const auto ask = parsed && parsed->is_object() ? *parsed : Json::object();
	Json out{{"v", kGateVersion}, {"id", text(ask, "id", kMaxId)}, {"worker", worker}};
	const auto version = ask.find("v");
	if (const auto wait = throttled(worker); wait > 0) {
		out["refused"] = "busy";
		out["retryAfterMs"] = wait;
	} else if (version == ask.end() || *version != Json(kGateVersion) || out.at("id") == Json("")) {
		out["refused"] = "bad_request";
	} else {
		out.update(serve(worker, ask));
	}
	return lapilli::json::stringify(out);
}

Json Gate::serve(const std::string& worker, const Json& ask) {
	const auto said = [](int status, std::string body) { return Json{{"status", status}, {"body", std::move(body)}}; };
	const auto call = text(ask, "call", 16);
	if (call == "hello") return said(200, "{}");
	const auto kind = call == "launcher" ? std::optional(chain::RelayCall::Launcher)
		: call == "attempt"				 ? std::optional(chain::RelayCall::Attempt)
		: call == "state"				 ? std::optional(chain::RelayCall::State)
		: call == "harness"				 ? std::optional(chain::RelayCall::Harness)
		: call == "think"				 ? std::optional(chain::RelayCall::Think)
		: call == "loop"				 ? std::optional(chain::RelayCall::Loop)
		: call == "review"				 ? std::optional(chain::RelayCall::Review)
										 : std::nullopt;
	if (!kind) return said(400, R"({"error":"invalid_body"})");
	if (*kind == chain::RelayCall::Think && !tokens_.thinks(worker)) return said(403, R"({"error":"thinking_not_allowed"})");
	if (*kind == chain::RelayCall::Review && !tokens_.reviews(worker)) return said(403, R"({"error":"reviews_not_allowed"})");
	const auto params = ask.find("params");
	const auto answer = relay_.answer(*kind, worker, params == ask.end() ? Json() : *params);
	auto body = lapilli::json::stringify(answer.body);
	//予約の問い合わせで、前と同じ中身なら、中身を送らない
	const auto known = text(ask, "known", 64);
	if (!known.empty() && answer.status == 200 && known == lapilli::crypto::sha256_hex(body)) return said(304, "");
	return said(answer.status, std::move(body));
}

Json Gate::workers() {
	auto out = tokens_.view();
	const std::lock_guard lock(mutex_);
	for (auto& row : out) {
		const auto name = row.at("service").get<std::string>();
		const auto seen = traffic_.find(name);
		row["controlUrl"] = options_.url.base;
		row["connected"] = lines_.contains(name);
		row["lastSeenAt"] = seen == traffic_.end() ? Json(nullptr) : Json(shared::format_iso_ms(seen->second.seen_at));
	}
	return out;
}

} // namespace concordia::worker_gate
