// Domain: knowledge-flow
#include "knowledge/intake.hpp"

#include "chat_relay/surface.hpp"

#include <lapilli/text.hpp>

#include <stdexcept>

namespace concordia::knowledge {

namespace {

constexpr int kPrivateThread = 12;
constexpr std::uint64_t kManageGuild = 1ULL << 5;
constexpr std::string_view kBooks = "📚";

std::string text_at(const Json& value, const char* key) { return value.is_object() ? org::text_of(value, key).value_or("") : ""; }
Json object_at(const Json& value, const char* key) { return value.is_object() && value.contains(key) && value.at(key).is_object() ? value.at(key) : Json::object(); }

//異体字セレクタの有無は同じと見る
bool is_books(const Json& emoji) {
	if (!text_at(emoji, "id").empty()) return false;
	auto name = text_at(emoji, "name");
	if (name.ends_with("\uFE0F")) name.erase(name.size() - 3);
	return name == kBooks;
}

} // namespace

bool DiscordIntake::registered(const std::string& channel_id) const { return is_watched(store_, {"discord", deps_.guild->id(), channel_id}); }

std::optional<std::string> DiscordIntake::watched(const std::string& channel_id, const std::optional<discussion::ChannelPlace>& place) const {
	if (registered(channel_id)) return channel_id;
	if (!place || !place->parent_id || (place->type != 10 && place->type != 11) || !registered(*place->parent_id)) return std::nullopt;
	return place->parent_id;
}

bool DiscordIntake::handles(const std::string& event, const Json& data) {
	if (text_at(data, "guild_id") != deps_.guild->id()) return false;
	if (event == "MESSAGE_REACTION_ADD") return is_books(object_at(data, "emoji"));
	if (event == "MESSAGE_CREATE" && is_watch_command(text_at(data, "content"))) return true;
	return (event == "MESSAGE_CREATE" || event == "MESSAGE_UPDATE") && watched(text_at(data, "channel_id"), places_.known(text_at(data, "channel_id")));
}

void DiscordIntake::handle(const std::string& event, const Json& data) {
	if (event == "MESSAGE_REACTION_ADD") return react(data);
	if (event == "MESSAGE_CREATE" && is_watch_command(text_at(data, "content"))) return command(data);
	const auto channel = text_at(data, "channel_id");
	const auto watch = watched(channel, places_.find(channel));
	if (!watch || !auto_receive(store_)) return;
	const bool edited = event == "MESSAGE_UPDATE";
	auto post = discussion::parse_post(data);
	//書き換えの知らせは一部だけのことがあるので、投稿を読み直す
	if (edited && (!post || !data.contains("content"))) post = discussion::parse_post(deps_.guild->message(channel, text_at(data, "id")));
	if (!post || (edited && (!post->edited_at || is_watch_command(post->content)))) return;
	receive(*post, *watch, post->id + ":" + (post->edited_at ? std::to_string(*post->edited_at) : "new"), edited);
}

void DiscordIntake::receive(const discussion::Post& post, const std::string& watch, const std::string& event_id, bool once) {
	if (!post.human || post.content.empty()) return;
	const auto place = places_.find(post.channel_id);
	const bool thread = place && place->type >= 10 && place->type <= kPrivateThread;
	const auto team = "discord:" + deps_.guild->id();
	receive_articles(store_, {team, team + ":" + watch, event_id,
		{post.id, thread ? "thread:" + post.channel_id : "post:" + post.channel_id + ":" + post.id, article_links(post.content)}, once});
}

void DiscordIntake::react(const Json& data) {
	const auto user = text_at(data, "user_id");
	const auto account = object_at(object_at(data, "member"), "user");
	if (user.empty() || (account.contains("bot") && account.at("bot") == Json(true))) return;
	if (!deps_.intake_allowed(user)) {
		deps_.log("knowledge reaction ignored unauthorized user=" + user);
		return;
	}
	const auto channel = text_at(data, "channel_id");
	const auto post = discussion::parse_post(deps_.guild->message(channel, text_at(data, "message_id")));
	if (!post) return;
	const bool direct = registered(channel);
	const auto place = places_.find(channel);
	if (!place || (place->type == kPrivateThread && !direct)) return;
	const bool thread = place->type >= 10 && place->type <= kPrivateThread;
	receive(*post, !direct && thread && place->parent_id ? *place->parent_id : channel, "reaction:" + post->id, true);
}

void DiscordIntake::command(const Json& data) {
	const auto post = discussion::parse_post(data);
	const auto wanted = parse_watch_command(text_at(data, "content"));
	if (!post || !post->human || !wanted) return;
	const auto reply = [&](const std::string& text) { deps_.guild->send(post->channel_id, chat_relay::reply_body(post->id, text)); };
	std::vector<std::string> roles;
	if (const auto member = object_at(data, "member"); member.contains("roles") && member.at("roles").is_array()) {
		for (const auto& role : member.at("roles")) {
			if (role.is_string()) roles.push_back(role.get<std::string>());
		}
	}
	if ((deps_.guild->info().permissions_of(post->author_id, roles) & kManageGuild) == 0) return reply("監視先の変更にはサーバー管理権限が必要です。");
	const auto target = wanted->link ? parse_watch_target(*wanted->link) : WatchTarget{"discord", deps_.guild->id(), post->channel_id};
	if (!target || target->platform != "discord" || target->team != deps_.guild->id()) return reply("このサーバーのチャンネルリンクを指定してください。");
	change_watch(store_, *target, wanted->add);
	const std::string trigger = !wanted->add ? "" : auto_receive(store_) ? "\n自動受付がオンなので、このチャンネルの投稿の記事 URL を取り込みます。" : "\n記事の URL がある投稿に 📚 を付けると取り込みます (自動受付はオフです)。";
	reply(std::string("記事の監視を") + (wanted->add ? "登録" : "解除") + "しました。 <#" + target->channel + ">" + trigger);
}

void receive_slack_message(org::Store& store, const SlackIntakeDeps& deps, const std::string& team, const std::string& event_id, const Json& event) {
	const auto channel = text_at(event, "channel");
	if (team.empty() || channel.empty() || !auto_receive(store)) return;
	if (!deps.scopes.contains(team + "/" + channel) && !is_watched(store, {"slack", team, channel})) return;
	const auto submission = article_submission(event, deps.bot_user_id());
	if (submission) receive_articles(store, {team, channel, event_id, *submission, text_at(event, "subtype") == "message_changed"});
}

bool is_slack_books(const Json& event) {
	const auto name = text_at(event, "reaction");
	return text_at(event, "type") == "reaction_added" && name.substr(0, name.find("::")) == "books" && text_at(object_at(event, "item"), "type") == "message";
}

void receive_slack_books(org::Store& store, const SlackIntakeDeps& deps, const std::string& team, const Json& event) {
	const auto item = object_at(event, "item");
	const auto channel = text_at(item, "channel");
	const auto ts = text_at(item, "ts");
	const auto user = text_at(event, "user");
	const auto bot = deps.bot_user_id();
	if (team.empty() || channel.empty() || ts.empty() || user.empty() || user == bot) return;
	if (!deps.intake_allowed(user)) {
		deps.log("knowledge reaction ignored unauthorized user=" + user);
		return;
	}
	const auto found = deps.api->call_form("conversations.replies", {{"channel", channel}, {"ts", ts}, {"latest", ts}, {"oldest", ts}, {"inclusive", "true"}, {"limit", "10"}});
	if (!found.ok) throw std::runtime_error(found.error);
	const Json* message = nullptr;
	if (found.body->contains("messages") && found.body->at("messages").is_array()) {
		for (const auto& candidate : found.body->at("messages")) {
			if (!message && text_at(candidate, "ts") == ts) message = &candidate;
		}
	}
	if (!message) {
		deps.log("knowledge reaction ignored; message not found channel=" + channel);
		return;
	}
	if (!text_at(*message, "bot_id").empty() || text_at(*message, "subtype") == "bot_message") return;
	//TS 版と同じく、投稿の種類は見ずに普通の投稿として受ける
	Json post{{"ts", ts}, {"text", text_at(*message, "text")}, {"user", text_at(*message, "user")}};
	if (const auto thread = org::text_of(*message, "thread_ts")) post["thread_ts"] = *thread;
	if (const auto submission = article_submission(post, bot)) receive_articles(store, {team, channel, "reaction:" + ts, *submission, true});
}

} // namespace concordia::knowledge
