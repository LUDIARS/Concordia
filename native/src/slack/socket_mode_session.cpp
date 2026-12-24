// Domain: chat-platforms
#include "slack/socket_mode_session.hpp"

namespace concordia::slack {

using lapilli::json::Json;

namespace {

std::string text_at(const Json& object, const char* key) {
	if (!object.is_object()) return {};
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string()) return {};
	return it->get<std::string>();
}

//Slack の reason は英小文字と _ だけ。違う形ならログに出さない
std::string safe_reason(const std::string& reason) {
	if (reason.empty() || reason.size() > 64) return "unknown";
	for (const char c : reason) {
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return "unknown";
	}
	return reason;
}

} // namespace

std::string ack_frame(const std::string& envelope_id, const std::optional<Json>& payload) {
	Json frame = Json::object();
	frame["envelope_id"] = envelope_id;
	if (payload) frame["payload"] = *payload;
	return lapilli::json::stringify(frame);
}

SocketEffects SocketModeSession::on_text(const std::string& text) {
	SocketEffects effects;
	const auto frame = lapilli::json::try_parse(text);
	if (!frame || !frame->is_object()) return effects;
	const std::string type = text_at(*frame, "type");
	const std::string envelope_id = text_at(*frame, "envelope_id");
	if (type == "hello") {
		hello_ = true;
		effects.hello = true;
		return effects;
	}
	if (type == "disconnect") {
		const std::string reason = safe_reason(text_at(*frame, "reason"));
		if (reason == "link_disabled") {
			effects.fatal = true;
			effects.reason = "socket mode is disabled for this app (link_disabled)";
			return effects;
		}
		effects.reconnect = true;
		effects.immediate = true;
		effects.reason = "slack asked to reconnect (" + reason + ")";
		return effects;
	}
	if (envelope_id.empty()) return effects;
	if (type == "slash_commands") {
		const auto payload = frame->find("payload");
		if (payload != frame->end() && payload->is_object()) {
			SlashEnvelope slash;
			slash.envelope_id = envelope_id;
			slash.command = text_at(*payload, "command");
			slash.text = text_at(*payload, "text");
			slash.team_id = text_at(*payload, "team_id");
			slash.channel_id = text_at(*payload, "channel_id");
			slash.user_id = text_at(*payload, "user_id");
			effects.slash.push_back(std::move(slash));
			return effects;
		}
	}
	if (forward_events_ && (type == "events_api" || type == "interactive")) {
		const auto payload = frame->find("payload");
		if (payload != frame->end() && payload->is_object()) {
			effects.events.push_back({envelope_id, type, *payload});
			return effects;
		}
	}
	//受け手の無いものも、Slack が送り直さないよう受け取ったことだけを返す
	effects.send.push_back(ack_frame(envelope_id));
	return effects;
}

SocketEffects SocketModeSession::on_closed(int close_code) {
	SocketEffects effects;
	effects.reconnect = true;
	effects.reason = "socket closed (" + std::to_string(close_code) + ")";
	hello_ = false;
	return effects;
}

} // namespace concordia::slack
