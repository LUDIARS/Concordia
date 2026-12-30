// Domain: chat-platforms
#include "notify/discord_gateway_session.hpp"

#include <algorithm>
#include <cmath>

namespace concordia::notify {

using lapilli::json::Json;

bool gateway_close_is_fatal(int close_code) {
	//4004 Authentication failed / 4010 Invalid shard / 4011 Sharding required / 4012 Invalid API version
	//4013 Invalid intent(s) / 4014 Disallowed intent(s)
	return close_code == 4004 || (close_code >= 4010 && close_code <= 4014);
}

bool gateway_close_needs_fresh_session(int close_code) { return close_code == 4007 || close_code == 4009; }

GatewaySession::GatewaySession(std::string token, int intents, double jitter)
	: token_(std::move(token)), intents_(intents), jitter_(std::clamp(jitter, 0.0, 1.0)) {}

void GatewaySession::opened() {
	awaiting_ack_ = false;
	hello_ = false;
}

void GatewaySession::forget_session() {
	session_id_.reset();
	resume_url_.reset();
	seq_.reset();
}

std::optional<std::string> GatewaySession::resume_url() const { return session_id_ ? resume_url_ : std::nullopt; }

std::string GatewaySession::heartbeat_frame() const {
	Json frame = Json::object();
	frame["op"] = 1;
	frame["d"] = seq_ ? Json(*seq_) : Json(nullptr);
	return lapilli::json::stringify(frame);
}

namespace {

std::optional<std::string> string_at(const Json& object, const char* key) {
	if (!object.is_object()) return std::nullopt;
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

} // namespace

GatewayEffects GatewaySession::on_text(const std::string& text) {
	GatewayEffects out;
	const auto frame = lapilli::json::try_parse(text);
	if (!frame || !frame->is_object()) return out;
	const auto op_it = frame->find("op");
	if (op_it == frame->end() || !op_it->is_number_integer()) return out;
	const int op = op_it->get<int>();
	const Json data = frame->contains("d") ? frame->at("d") : Json(nullptr);
	switch (op) {
	case 10: {	//HELLO
		if (!data.is_object() || !data.contains("heartbeat_interval") || !data["heartbeat_interval"].is_number()) {
			out.reconnect = GatewayReconnect{true, std::chrono::milliseconds(1000)};
			out.reason = "hello without heartbeat_interval";
			return out;
		}
		const double interval = data["heartbeat_interval"].get<double>();
		if (!(interval >= 1000) || interval > 600000) {
			out.reconnect = GatewayReconnect{true, std::chrono::milliseconds(1000)};
			out.reason = "hello with odd heartbeat_interval";
			return out;
		}
		hello_ = true;
		out.heartbeat_interval = std::chrono::milliseconds(static_cast<std::int64_t>(interval));
		out.first_heartbeat = std::chrono::milliseconds(static_cast<std::int64_t>(std::floor(interval * jitter_)));
		Json reply = Json::object();
		if (session_id_ && seq_) {
			reply["op"] = 6;
			Json d = Json::object();
			d["token"] = token_;
			d["session_id"] = *session_id_;
			d["seq"] = *seq_;
			reply["d"] = std::move(d);
		} else {
			forget_session();
			reply["op"] = 2;
			Json d = Json::object();
			d["token"] = token_;
			d["intents"] = intents_;
			Json properties = Json::object();
			properties["os"] = "linux";
			properties["browser"] = "concordia";
			properties["device"] = "concordia";
			d["properties"] = std::move(properties);
			reply["d"] = std::move(d);
		}
		out.send.push_back(lapilli::json::stringify(reply));
		return out;
	}
	case 11:	//HEARTBEAT ACK
		awaiting_ack_ = false;
		return out;
	case 1:	//HEARTBEAT の求め: すぐ打つ
		out.send.push_back(heartbeat_frame());
		return out;
	case 7:	//RECONNECT
		out.reconnect = GatewayReconnect{true, std::chrono::milliseconds(0)};
		out.reason = "server asked to reconnect";
		return out;
	case 9: {	//INVALID SESSION
		const bool resumable = data.is_boolean() && data.get<bool>();
		if (!resumable) forget_session();
		//Discord は 1〜5 秒おくよう求める。ゆらぎを使って間に入れる
		out.reconnect = GatewayReconnect{resumable, std::chrono::milliseconds(1000 + static_cast<std::int64_t>(4000 * jitter_))};
		out.reason = resumable ? "invalid session (resumable)" : "invalid session";
		return out;
	}
	case 0: {	//DISPATCH
		if (const auto s = frame->find("s"); s != frame->end() && s->is_number_integer()) seq_ = s->get<std::int64_t>();
		const auto type = string_at(*frame, "t");
		if (!type) return out;
		if (*type == "READY") {
			session_id_ = string_at(data, "session_id");
			resume_url_ = string_at(data, "resume_gateway_url");
			if (data.is_object() && data.contains("user")) bot_user_id_ = string_at(data["user"], "id");
			if (data.is_object() && data.contains("application")) application_id_ = string_at(data["application"], "id");
			out.ready = true;
			return out;
		}
		if (*type == "RESUMED") {
			out.ready = true;
			return out;
		}
		out.dispatch.push_back(GatewayDispatch{*type, data});
		return out;
	}
	default:
		return out;
	}
}

GatewayEffects GatewaySession::on_heartbeat_due() {
	GatewayEffects out;
	if (!hello_) return out;
	if (awaiting_ack_) {
		//前の鼓動に ACK が来ていない: 死んだ接続 (zombied)。続きから繋ぎ直す
		out.reconnect = GatewayReconnect{true, std::chrono::milliseconds(0)};
		out.reason = "heartbeat not acknowledged";
		return out;
	}
	awaiting_ack_ = true;
	out.send.push_back(heartbeat_frame());
	return out;
}

GatewayEffects GatewaySession::on_closed(int close_code) {
	GatewayEffects out;
	if (gateway_close_is_fatal(close_code)) {
		out.fatal = true;
		out.reason = "gateway closed with " + std::to_string(close_code) + " (not retried)";
		return out;
	}
	if (gateway_close_needs_fresh_session(close_code)) forget_session();
	out.reconnect = GatewayReconnect{can_resume(), std::chrono::milliseconds(1000)};
	out.reason = "gateway closed" + (close_code ? " with " + std::to_string(close_code) : std::string());
	return out;
}

} // namespace concordia::notify
