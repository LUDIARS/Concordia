#include "unity_hub/session.hpp"

#include <algorithm>

namespace concordia::unity_hub {

namespace {

constexpr const char* kViaCloudflare = "connection must come through Cloudflare";
constexpr const char* kOverseas = "connection from outside allowed countries is blocked";
constexpr const char* kTooManyRequests = "too many requests (60 per minute)";
constexpr const char* kTooManyPosts = "too many posts (10 per minute)";

std::optional<std::string> id_of(const std::optional<Token>& token) { return token ? std::optional(token->id) : std::nullopt; }
std::optional<std::string> user_of(const std::optional<Token>& token) { return token ? std::optional(token->user_id) : std::nullopt; }

} // namespace

bool Registry::add(const std::shared_ptr<Session>& session, const Token& token) {
	const std::lock_guard lock(mutex_);
	const auto same = std::count_if(entries_.begin(), entries_.end(), [&](const auto& row) { return row.second.token_id == token.id; });
	if (static_cast<std::size_t>(same) >= kConnectionsPerToken) return false;
	entries_[session.get()] = {session, token.id, token.user_id};
	return true;
}

void Registry::remove(const Session* session) {
	Entry released;	//最後の参照なら、鍵を放してから壊す
	const std::lock_guard lock(mutex_);
	const auto it = entries_.find(session);
	if (it == entries_.end()) return;
	released = std::move(it->second);
	entries_.erase(it);
}

std::size_t Registry::size() const {
	const std::lock_guard lock(mutex_);
	return entries_.size();
}

std::vector<Registry::Entry> Registry::entries() const {
	const std::lock_guard lock(mutex_);
	std::vector<Entry> out;
	for (const auto& [session, entry] : entries_) out.push_back(entry);
	return out;
}

void Registry::close_tokens(const std::vector<std::string>& token_ids, const std::string& reason) {
	for (const auto& entry : entries()) {
		if (std::find(token_ids.begin(), token_ids.end(), entry.token_id) != token_ids.end()) entry.session->terminate(kCloseUnauthorized, reason);
	}
}

void Registry::close_user(const std::string& user_id) {
	for (const auto& entry : entries()) {
		if (entry.user_id == user_id) entry.session->terminate(kCloseForbidden, "left GLab guild");
	}
}

void Registry::close_all(int code, const std::string& reason) {
	for (const auto& entry : entries()) entry.session->terminate(code, reason);
}

void Registry::deliver(const std::string& channel_id, const Json& message, const Methods& methods) {
	for (const auto& entry : entries()) {
		if (!entry.session->subscribed(channel_id) || !methods.can_read(entry.user_id, channel_id)) continue;
		Json data{{"channelId", channel_id}};
		data.update(message);
		entry.session->push_event("discord.message", data);
	}
}

GeoVerdict GeoGuard::admit(const Origin& origin, const std::string& channel) {
	auto verdict = evaluate_geo(origin, deps_.allowed_countries, deps_.policy);
	if (verdict.reason == GeoVerdict::Reason::not_via_cloudflare) {
		deps_.store->record({"geo", std::nullopt, std::nullopt, std::nullopt, verdict.masked_ip, channel + ".connect", "rejected_not_via_cloudflare"});
	}
	return verdict;
}

bool GeoGuard::allow(const GeoVerdict& verdict, const Token& token, const std::string& channel) {
	if (!verdict.overseas) return verdict.allow;
	const bool blocked = !verdict.allow;
	deps_.store->record({"geo", token.id, token.user_id, verdict.country, verdict.masked_ip, channel + ".connect", std::string(name_of(verdict.reason))});
	if (notices_.try_pass(token.id + '\0' + verdict.country.value_or("??"), deps_.now_ms())) {
		try {
			deps_.guild->notify_overseas({token.label, token.user_id, verdict.country, verdict.masked_ip, std::string(name_of(deps_.policy)), blocked});
		} catch (const std::exception& error) {
			deps_.warn(std::string("overseas notice failed: ") + error.what());
		}
	}
	return !blocked;
}

bool Session::move_to(State from, State to) {
	const std::lock_guard lock(mutex_);
	if (state_ != from) return false;
	state_ = to;
	return true;
}

void Session::send(std::string text) {
	const std::lock_guard lock(mutex_);
	if (state_ != State::closed) socket_.send(std::move(text));
}

bool Session::is_open() const {
	const std::lock_guard lock(mutex_);
	return state_ == State::open;
}

bool Session::subscribed(const std::string& channel_id) const {
	const std::lock_guard lock(mutex_);
	return state_ == State::open && subscriptions_.contains(channel_id);
}

void Session::push_event(const std::string& event, const Json& data) {
	const std::lock_guard lock(mutex_);
	if (state_ == State::open) socket_.send(event_frame(event, data));
}

void Session::terminate(int code, const std::string& reason) {
	{
		const std::lock_guard lock(mutex_);
		if (state_ == State::closed) return;
		state_ = State::closed;
		socket_.close(code, reason);
	}
	deps_.registry->remove(this);
}

void Session::closed() {
	{
		const std::lock_guard lock(mutex_);
		state_ = State::closed;
	}
	deps_.registry->remove(this);
}

void Session::start() {
	verdict_ = deps_.geo->admit(origin_, "ws");
	if (verdict_.reason == GeoVerdict::Reason::not_via_cloudflare) return terminate(kCloseForbidden, kViaCloudflare);
	if (const auto token = bearer_token(authorization_)) authenticate(*token, std::nullopt);
}

void Session::auth_timed_out() {
	if (!move_to(State::awaiting_auth, State::authenticating)) return;
	record_auth(std::nullopt, "timeout");
	terminate(kCloseUnauthorized, "auth required");
}

void Session::receive(const std::string& text, bool binary) {
	if (binary) return send(error_frame(std::nullopt, ErrorCode::invalid_request, "binary frames are not supported"));
	const auto frame = parse_frame(text);
	if (is_open()) return run(frame);
	if (frame.kind == Frame::Kind::auth) return authenticate(frame.token, frame.id);
	if (!move_to(State::awaiting_auth, State::authenticating)) return;
	record_auth(std::nullopt, "missing_auth_frame");
	terminate(kCloseUnauthorized, "auth required");
}

void Session::authenticate(const std::string& plain, const std::optional<std::string>& frame_id) {
	if (!move_to(State::awaiting_auth, State::authenticating)) return;
	Authenticator::Outcome outcome;
	try {
		outcome = deps_.authenticator->authenticate(plain);
	} catch (...) {
		//Discord に確かめられない。待たせずに閉じ、つなぎ直してもらう
		const auto error = current_error();
		record_auth(std::nullopt, std::string(name_of(error.code)));
		send(error_frame(frame_id, error.code, error.what()));
		return terminate(kCloseTryAgainLater, "try again later");
	}
	if (!outcome.identity) {
		record_auth(outcome.token, outcome.reason);
		return terminate(outcome.code() == ErrorCode::forbidden ? kCloseForbidden : kCloseUnauthorized, outcome.reason);
	}
	identity_ = std::move(outcome.identity);
	const auto& token = identity_->token;
	if (!deps_.geo->allow(verdict_, token, "ws")) return terminate(kCloseForbidden, kOverseas);
	if (!deps_.registry->add(shared_from_this(), token)) {
		record_auth(token, "too_many_connections");
		send(error_frame(frame_id, ErrorCode::rate_limited, "too many concurrent connections for this token"));
		return terminate(kCloseTooMany, "too many connections");
	}
	//確かめている間に閉じていたら、入れた登録を消す
	if (!move_to(State::authenticating, State::open)) return deps_.registry->remove(this);
	record_auth(token, "ok");
	//ヘッダーでの認証には何も返さない
	if (frame_id) send(result_frame(*frame_id, Json{{"authenticated", true}}));
}

void Session::run(const Frame& frame) {
	if (frame.kind == Frame::Kind::auth) return send(error_frame(frame.id, ErrorCode::invalid_request, "already authenticated"));
	if (frame.kind == Frame::Kind::invalid) return send(error_frame(frame.id, ErrorCode::invalid_request, frame.problem));
	const auto& token = identity_->token;
	if (!deps_.authenticator->still_active(token)) return terminate(kCloseUnauthorized, "token is no longer valid");
	const auto now = deps_.now_ms();
	if (!requests_.try_hit("connection", now)) return send(error_frame(frame.id, ErrorCode::rate_limited, kTooManyRequests));
	if (is_posting_method(frame.type) && !deps_.registry->posts.try_hit(token.user_id, now)) {
		return send(error_frame(frame.id, ErrorCode::rate_limited, kTooManyPosts));
	}
	std::string answer;
	std::string result = "ok";
	try {
		const auto subscribe = [this](const std::string& channel_id, bool on) {
			const std::lock_guard lock(mutex_);
			if (on) subscriptions_.insert(channel_id);
			else subscriptions_.erase(channel_id);
		};
		answer = result_frame(*frame.id, deps_.methods->call(*identity_, subscribe, frame.type, frame.payload));
	} catch (...) {
		const auto error = current_error();
		result = name_of(error.code);
		answer = error_frame(frame.id, error.code, error.what());
	}
	deps_.store->record({"operation", token.id, token.user_id, verdict_.country, verdict_.masked_ip, frame.type.substr(0, 64), result});
	send(std::move(answer));
}

void Session::record_auth(const std::optional<Token>& token, const std::string& result) const {
	deps_.store->record({"auth", id_of(token), user_of(token), verdict_.country, verdict_.masked_ip, "ws.auth", result});
}

HttpAnswer http_error(ErrorCode code, const std::string& message) {
	return {http_status_of(code), Json{{"error", Json{{"code", name_of(code)}, {"message", message}}}}};
}

HttpAnswer ReportEndpoint::refuse(const std::optional<Token>& token, const HubError& error) const {
	deps_.store->record({"http", id_of(token), user_of(token), std::nullopt, std::nullopt, "melpomene.reports", std::string(name_of(error.code))});
	return http_error(error.code, error.what());
}

HttpAnswer ReportEndpoint::handle(const Origin& origin, const std::optional<std::string>& authorization, const std::string& body) {
	const auto verdict = deps_.geo->admit(origin, "http");
	if (verdict.reason == GeoVerdict::Reason::not_via_cloudflare) return http_error(ErrorCode::forbidden, kViaCloudflare);
	const auto plain = bearer_token(authorization);
	if (!plain) return refuse(std::nullopt, HubError(ErrorCode::unauthorized, "Authorization: Bearer <token> is required"));
	std::optional<Token> token;
	try {
		const auto outcome = deps_.authenticator->authenticate(*plain);
		if (!outcome.identity) return refuse(outcome.token, HubError(outcome.code(), outcome.reason));
		token = outcome.identity->token;
		if (!deps_.geo->allow(verdict, *token, "http")) return http_error(ErrorCode::forbidden, kOverseas);
		const auto now = deps_.now_ms();
		if (!requests_.try_hit(token->id, now)) return http_error(ErrorCode::rate_limited, kTooManyRequests);
		if (!deps_.registry->posts.try_hit(token->user_id, now)) return http_error(ErrorCode::rate_limited, kTooManyPosts);
		const auto report = lapilli::json::try_parse(body);
		if (!report) return http_error(ErrorCode::invalid_request, "body must be JSON");
		return {201, deps_.methods->submit_report(*outcome.identity, *report)};
	} catch (...) {
		return refuse(token, current_error());
	}
}

} // namespace concordia::unity_hub
