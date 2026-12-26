// Domain: governance
// Discord の PR キューのチャンネルの投稿 (TS 版 pr-queue-channel.ts・bot.ts の refreshPrQueue の写し)。説明は channel.hpp。
#include "pr/channel.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/text.hpp>

#include <cmath>

namespace concordia::pr {

using lapilli::json::Json;

std::int64_t read_queue_refresh_minutes(const std::optional<std::string>& raw) {
	if (!raw || lapilli::text::js_trim(*raw).empty()) return 0;
	const double value = lapilli::js_math::js_to_number(*raw);
	if (!std::isfinite(value)) throw std::invalid_argument("CONCORDIA_DISCORD_PR_QUEUE_REFRESH_MIN must be a number");
	if (value <= 0) return 0;
	return std::max<std::int64_t>(1, static_cast<std::int64_t>(std::floor(value)));
}

bool upsert_queue_channel_message(const QueueChannelPorts& ports, const std::string& channel_id, const std::string& content) {
	const auto message_id = ports.config_get(kPrQueueMessageKey);
	//書き換えられなければ (消えた・失敗) 新しく出す
	if (message_id && !message_id->empty() && ports.edit(channel_id, *message_id, content)) return true;
	const auto sent = ports.send(channel_id, content);
	if (!sent) return false;
	ports.config_set(kPrQueueMessageKey, *sent);
	return true;
}

QueueChannelPorts discord_queue_channel_ports(const notify::DiscordRest& rest, notify::DiscordConfigRepository& config) {
	QueueChannelPorts ports;
	ports.config_get = [&config](const std::string& key) { return config.get(key); };
	ports.config_set = [&config](const std::string& key, const std::string& value) { config.set(key, value); };
	ports.edit = [&rest](const std::string& channel, const std::string& message, const std::string& content) {
		return rest.edit_message(channel, message, content).outcome == notify::DiscordEditOutcome::edited;
	};
	ports.send = [&rest](const std::string& channel, const std::string& content) -> std::optional<std::string> {
		Json body = Json::object();
		body["content"] = content;
		Json allowed = Json::object();
		allowed["parse"] = Json::array();
		body["allowed_mentions"] = std::move(allowed);
		const auto sent = rest.call("POST", "/channels/" + channel + "/messages", body);
		if (!sent.ok || !sent.body || !sent.body->is_object()) return std::nullopt;
		const auto id = sent.body->find("id");
		if (id == sent.body->end() || !id->is_string()) return std::nullopt;
		return id->get<std::string>();
	};
	return ports;
}

SessionChannels::SessionChannels(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::optional<std::string> SessionChannels::channel_for(const std::string& session_id) {
	const std::lock_guard lock(mutex_);
	if (db_.table_columns("discord_session_channels").empty()) return std::nullopt;
	auto statement = db_.prepare("SELECT channel_id, status FROM discord_session_channels WHERE session_id = ?");
	statement.bind_all(session_id);
	const auto row = statement.first([](const lapilli::sqlite::Statement& s) {
		return std::make_pair(s.column_text(0), s.column_text(1));
	});
	if (!row || row->second == "ended" || row->first.empty()) return std::nullopt;
	return row->first;
}

void refresh_queue_channel(const QueueChannelRefresh& refresh) {
	const auto channel = refresh.ports.config_get(kPrQueueChannelKey);
	if (!channel || channel->empty()) {
		if (refresh.warn) refresh.warn("pr-queue channel unavailable (discord_config pr_queue_channel_id is not set)");
		return;
	}
	const auto queue = build_queue(*refresh.repo, refresh.now_sec());
	const auto content = queue_channel_content(queue, refresh.channel_for ? refresh.channel_for
																		   : std::function<std::optional<std::string>(const std::string&)>(
																				 [](const std::string&) { return std::nullopt; }));
	if (!upsert_queue_channel_message(refresh.ports, *channel, content) && refresh.warn) {
		refresh.warn("pr-queue channel update failed id=" + *channel);
	}
}

} // namespace concordia::pr
