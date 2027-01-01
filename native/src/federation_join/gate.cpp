// Domain: federation-join
// @implements SPEC-CC-FEDERATION-JOIN-GATE
#include "federation_join/gate.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::federation_join {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kRoot = "/federation/join";
constexpr std::size_t kOpenByCaller = 3;
constexpr int kAskEverySeconds = 5;

ServerResponse answer(int status, Json body) {
	body["contract"] = kContract;
	auto out = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(out.headers, "cache-control", "no-store");
	return out;
}
ServerResponse refused(int status, const std::string& why) { return answer(status, Json{{"error", why}}); }
ServerResponse busy(std::int64_t wait_ms, const char* why = "busy") {
	auto out = refused(429, why);
	lapilli::http::set_header(out.headers, "retry-after", std::to_string(std::max<std::int64_t>(1, (wait_ms + 999) / 1000)));
	return out;
}

std::string text(const Json& body, const char* name) {
	const auto it = body.find(name);
	return it != body.end() && it->is_string() ? it->get<std::string>() : std::string();
}
//決めた欄だけで、全部が文字列か。欄の値は文に入れない
bool only(const Json& body, std::initializer_list<std::string_view> names) {
	return std::ranges::all_of(body.items(), [&](const auto& item) { return item.value().is_string() && (item.key() == "contract" || std::ranges::find(names, item.key()) != names.end()); });
}

Json told(const Join& join) { return {{"join", join.id}, {"state", state_name(join.state)}, {"expiresAt", shared::format_iso_ms(join.expires_at)}, {"askEverySeconds", kAskEverySeconds}}; }

} // namespace

Gate::~Gate() { stop(); }

std::uint16_t Gate::start() {
	lapilli::http::ServerOptions server;
	server.port = options_.port;
	server.limits.body_bytes = kMaxJoinBody;
	server.limits.max_connections = 128;
	server.threads = 2;
	server_ = std::make_unique<lapilli::http::Server>(server, lapilli::http::synchronous([this](const ServerRequest& request) { return handle(request); }));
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
	if (options_.log) options_.log("federation join: " + line);
}

std::int64_t Gate::wait_to_apply(const std::string& caller) {
	const std::lock_guard lock(mutex_);
	const auto now = options_.now_ms();
	if (const auto wait = applies_by_caller_.take(caller, now); wait > 0) return wait;
	//1 人が、答えを待つ枠を埋めない
	const auto over = [&](const std::string& id) {
		const auto join = book_.find(id);
		return !join || (join->state != State::pending && join->state != State::approved) || join->expires_at <= now;
	};
	for (auto at = open_by_caller_.begin(); at != open_by_caller_.end();) {
		std::erase_if(at->second, over);
		at = at->second.empty() ? open_by_caller_.erase(at) : std::next(at);
	}
	if (const auto found = open_by_caller_.find(caller); found != open_by_caller_.end() && found->second.size() >= kOpenByCaller) return 60'000;
	return applies_.take("", now);
}

ServerResponse Gate::unknown(const std::string& caller) {
	const std::lock_guard lock(mutex_);
	const auto wait = strangers_.take(caller, options_.now_ms());
	return wait > 0 ? busy(wait) : refused(404, "unknown_join");
}

ServerResponse Gate::handle(const ServerRequest& request) {
	const auto count = [&](std::string_view name) { return std::ranges::count_if(request.headers, [&](const auto& field) { return lapilli::text::ascii_lower(field.first) == name; }); };
	//ブラウザは、別の場所からの要求に必ず Origin を付ける。この口はブラウザを相手にしない
	if (count("host") != 1 || request.header("host") != std::optional(options_.url.host) || request.header("origin")) return refused(403, "not_allowed");
	const auto caller = federation::entrance_caller(request.remote_address, request.headers);
	if (!caller) return refused(403, "not_allowed");
	const auto verb = request.path == kRoot ? std::string("apply") : request.path.starts_with(std::string(kRoot) + "/") ? request.path.substr(kRoot.size() + 1) : std::string();
	if (!request.query.empty() || (verb != "apply" && verb != "status" && verb != "claim") || request.path == std::string(kRoot) + "/apply") return refused(404, "not_found");
	if (request.method != "POST") return refused(405, "method_not_allowed");
	const auto body = lapilli::text::ascii_lower(request.header("content-type").value_or("")).starts_with("application/json") && request.body.size() <= kMaxJoinBody ? lapilli::json::try_parse(request.body) : std::nullopt;
	if (!body || !body->is_object()) return refused(400, "invalid_body");
	if (text(*body, "contract") != kContract) return refused(400, "unsupported_contract");
	try {
		if (verb == "apply") return apply(*body, *caller);
		return verb == "status" ? status(*body, *caller) : claim(*body, *caller);
	} catch (const std::exception& failure) {
		say(std::string("failed: ") + failure.what());
		return refused(500, "internal_error");
	}
}

ServerResponse Gate::apply(const Json& body, const std::string& caller) {
	if (const auto wait = wait_to_apply(caller); wait > 0) return busy(wait);
	if (!only(body, {"siteId", "name", "platform", "version", "scope", "pollChallenge", "claimChallenge"})) return refused(400, "invalid_body");
	//任せられる範囲は 1 つだけ。広げるのは、つながった後に人が決める
	if (text(body, "scope") != kScopeConnect) return refused(400, "unsupported_scope");
	const auto made = book_.apply({.site_id = text(body, "siteId"), .name = text(body, "name"), .platform = text(body, "platform"), .version = text(body, "version"), .poll_challenge = text(body, "pollChallenge"), .claim_challenge = text(body, "claimChallenge")});
	if (!made) return made.error() == "too_many_joins" ? busy(60'000, "too_many_joins") : refused(made.error() == "challenge_used" ? 409 : 400, made.error());
	{
		const std::lock_guard lock(mutex_);
		auto& mine = open_by_caller_[caller];
		if (std::ranges::find(mine, made->id) == mine.end()) mine.push_back(made->id);
	}
	say(made->id + " asks to connect as " + made->site_id);
	auto out = told(*made);
	out["code"] = made->code;
	if (!options_.screen_url.empty()) out["approveAt"] = options_.screen_url;
	return answer(201, std::move(out));
}

ServerResponse Gate::status(const Json& body, const std::string& caller) {
	const auto id = text(body, "join");
	const auto join = only(body, {"join", "pollKey", "withdraw"}) ? book_.poll(id, text(body, "pollKey")) : std::nullopt;
	if (!join) return unknown(caller);
	if (body.contains("withdraw")) {
		if (text(body, "withdraw") != "yes") return refused(400, "invalid_body");
		if (!book_.cancel(id, text(body, "pollKey"))) return refused(409, state_name(join->state));
		say(id + " was withdrawn by the one who asked");
		return answer(200, Json{{"join", id}, {"state", state_name(State::cancelled)}});
	}
	{
		const std::lock_guard lock(mutex_);
		if (const auto wait = asks_.take(id, options_.now_ms()); wait > 0) return busy(wait);
	}
	return answer(200, told(*join));
}

ServerResponse Gate::claim(const Json& body, const std::string& caller) {
	const auto given = only(body, {"join", "claimKey", "claimId"}) ? book_.claim(text(body, "join"), text(body, "claimKey"), text(body, "claimId")) : std::unexpected(std::string("unknown_join"));
	if (!given) {
		if (given.error() == "unknown_join") return unknown(caller);
		return refused(given.error() == "not_approved" || given.error() == "site_taken" ? 409 : 410, given.error());
	}
	const auto& join = given->join;
	//前の資格でつながっている物があれば、新しい資格を渡す前に切る
	if (!given->again && options_.disconnect) options_.disconnect(join.site_id);
	say(join.id + (given->again ? " received its credential again" : " received its credential") + " (site " + join.site_id + ")");
	return answer(200, Json{{"join", join.id}, {"state", state_name(join.state)}, {"siteId", join.site_id}, {"scope", join.scope}, {"token", given->token}, {"connectBy", shared::format_iso_ms(join.expires_at)}});
}

} // namespace concordia::federation_join
