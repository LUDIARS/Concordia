// Domain: consultation
#include "private_rooms/hideout.hpp"

#include <algorithm>
#include <map>

namespace concordia::private_rooms {

namespace {

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS hideouts (
  id TEXT PRIMARY KEY, guild_id TEXT NOT NULL, requester_id TEXT NOT NULL, channel_id TEXT UNIQUE,
  status TEXT NOT NULL CHECK (status IN ('provisioning', 'open', 'closed')), viewers_json TEXT NOT NULL, initial_message_id TEXT, pending_json TEXT
);
CREATE INDEX IF NOT EXISTS hideouts_by_guild_status ON hideouts(guild_id, status);
)SQL";

constexpr const char* kGuidance =
	"ここは個人相談の部屋です。相談者本人・このサーバーの講師とスタッフのうち権限を持つ人・Bot が閲覧できます。\n"
	"人同士で相談する部屋です。AI は投稿を読まず、返信や要約もしません。\n"
	"相談者本人と権限者は `/hideout invite` で人を招待し、`/hideout remove` で閲覧者から外せます。\n"
	"`/hideout close` で相談を終了できます。部屋と投稿は残り、閲覧できますが書き込みはできなくなります。";
constexpr std::size_t kHistoryPage = 100;

Json viewers_json(const std::vector<Viewer>& viewers) {
	Json out = Json::array();
	for (const auto& viewer : viewers) out.push_back(Json{{"id", viewer.id}, {"reason", viewer.reason}});
	return out;
}

std::string operation_json(const HideoutOperation& operation) {
	Json out{{"action", operation.action}};
	if (operation.action != "close") out["userId"] = operation.user_id;
	return lapilli::json::stringify(out);
}

Hideout to_hideout(const Json& row) {
	Hideout out;
	out.id = row.at("id").get<std::string>();
	out.guild_id = row.at("guild_id").get<std::string>();
	out.requester_id = row.at("requester_id").get<std::string>();
	out.channel_id = org::text_of(row, "channel_id");
	out.status = row.at("status").get<std::string>();
	const auto viewers = lapilli::json::parse(row.at("viewers_json").get<std::string>());
	for (const auto& viewer : viewers) out.viewers.push_back({viewer.at("id").get<std::string>(), viewer.at("reason").get<std::string>()});
	if (const auto pending = org::text_of(row, "pending_json")) {
		const auto operation = lapilli::json::parse(*pending);
		out.pending = HideoutOperation{operation.at("action").get<std::string>(), org::text_of(operation, "userId").value_or("")};
	}
	return out;
}

std::string channel_name(const Hideout& room) { return "hideout-" + room.id; }

Hideout applied(Hideout room, const HideoutOperation& operation) {
	if (operation.action == "close") {
		room.status = "closed";
		return room;
	}
	const auto listed = [&](const Viewer& viewer) { return viewer.id == operation.user_id; };
	if (operation.action == "remove") std::erase_if(room.viewers, listed);
	else if (std::none_of(room.viewers.begin(), room.viewers.end(), listed)) room.viewers.push_back({operation.user_id, "invited"});
	return room;
}

//サーバーにいる人だけ。確かめられなければ投げる
std::vector<std::string> present_members(const teams::Guild& guild, const std::vector<std::string>& candidates) {
	std::vector<std::string> out;
	for (const auto& id : candidates) {
		if (std::find(out.begin(), out.end(), id) != out.end()) continue;
		try {
			(void)guild.member(id);
			out.push_back(id);
		} catch (const teams::DiscordError& error) {
			if (!error.unknown_member()) throw;
		}
	}
	return out;
}

std::optional<teams::Channel> text_channel(const teams::Guild& guild, const std::string& channel_id) {
	auto out = guild.channel(channel_id);
	return out && out->is(teams::ChannelType::text) ? out : std::nullopt;
}

//作ったか分からない部屋を、依頼の ID の名前で探す
std::optional<teams::Channel> find_created(const teams::Guild& guild, const std::optional<std::string>& category_id, const Hideout& room) {
	if (!category_id) return std::nullopt;
	std::vector<teams::Channel> matches;
	for (const auto& channel : guild.channels()) {
		if (channel.is(teams::ChannelType::text) && channel.parent_id == category_id && channel.name == channel_name(room)) matches.push_back(channel);
	}
	return matches.size() == 1 ? std::optional(matches.front()) : std::nullopt;
}

std::string send_guidance(const teams::Guild& guild, const std::string& channel_id, const std::string& room_id, bool created) {
	if (!created) {
		//送った結果が分からない。もう一度送る前に、Bot の案内がもう無いかを見る
		const auto bot_id = guild.bot_user_id();
		std::optional<std::string> before;
		while (true) {
			const auto page = guild.messages(channel_id, before);
			for (const auto& message : page) {
				if (org::text_of(message.at("author"), "id") == bot_id && org::text_of(message, "content") == kGuidance) return message.at("id").get<std::string>();
			}
			if (page.size() < kHistoryPage) break;
			//新しい順なので最後が一番古い
			auto oldest = page.back().at("id").get<std::string>();
			if (before == oldest) throw std::runtime_error("hideout guidance history did not advance");
			before = std::move(oldest);
		}
	}
	const auto sent = guild.send(channel_id, Json{{"content", kGuidance}, {"allowed_mentions", Json{{"parse", Json::array()}}}, {"nonce", room_id}, {"enforce_nonce", true}});
	return org::text_of(sent, "id").value_or("");
}

} // namespace

std::string hideout_approver_role(const std::vector<Json>& departments) {
	for (const auto& department : departments) {
		const auto settings = lapilli::json::parse(department.at("settings_json").get<std::string>());
		const auto rules = settings.value("private", Json::object());
		if (rules.value("enabled", false) && rules.value("approver_min_role", std::string("manager")) == "executive") return "executive";
	}
	return "manager";
}

std::optional<std::string> refuse_operation(const Hideout& room, const std::string& actor_id, const HideoutOperation& operation) {
	if (room.status == "provisioning") return "not_ready";
	if (room.status == "closed") return "closed";
	const bool approver = std::any_of(room.viewers.begin(), room.viewers.end(), [&](const Viewer& v) { return v.id == actor_id && v.reason == "approver"; });
	if (actor_id != room.requester_id && !approver) return "not_allowed";
	if (operation.action == "remove" && operation.user_id == room.requester_id) return "cannot_remove_requester";
	return std::nullopt;
}

//---- 保存

void ensure_hideout_schema(lapilli::sqlite::Database& db) { db.exec(kSchema); }

bool HideoutStore::create(const std::string& id, const std::string& guild_id, const std::string& requester_id, const std::vector<Viewer>& viewers) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO hideouts (id, guild_id, requester_id, status, viewers_json) VALUES (?, ?, ?, 'provisioning', ?) ON CONFLICT(id) DO NOTHING",
			{id, guild_id, requester_id, lapilli::json::stringify(viewers_json(viewers))});
	}) == 1;
}

std::optional<Hideout> HideoutStore::find(const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM hideouts WHERE id = ?", {id}); });
	return row ? std::optional(to_hideout(*row)) : std::nullopt;
}

std::optional<Hideout> HideoutStore::find_by_channel(const std::string& guild_id, const std::string& channel_id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM hideouts WHERE guild_id = ? AND channel_id = ?", {guild_id, channel_id}); });
	return row ? std::optional(to_hideout(*row)) : std::nullopt;
}

std::vector<Hideout> HideoutStore::needs_recovery(const std::string& guild_id) {
	const auto rows = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT * FROM hideouts WHERE guild_id = ? AND (status = 'provisioning' OR pending_json IS NOT NULL)", {guild_id});
	});
	std::vector<Hideout> out;
	for (const auto& row : rows) out.push_back(to_hideout(row));
	return out;
}

void HideoutStore::bind_channel(const std::string& id, const std::string& channel_id) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE hideouts SET channel_id = ? WHERE id = ? AND status = 'provisioning' AND channel_id IS NULL", {channel_id, id});
	});
}

void HideoutStore::open(const std::string& id, const std::string& message_id) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE hideouts SET status = 'open', initial_message_id = ? WHERE id = ? AND status = 'provisioning'", {message_id, id});
	});
}

bool HideoutStore::begin(const std::string& id, const HideoutOperation& operation) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE hideouts SET pending_json = ? WHERE id = ? AND status = 'open' AND pending_json IS NULL", {operation_json(operation), id});
	}) == 1;
}

void HideoutStore::finish(const std::string& id, const HideoutOperation& operation, const Hideout& next) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE hideouts SET status = ?, viewers_json = ?, pending_json = NULL WHERE id = ? AND pending_json = ?",
			{next.status, lapilli::json::stringify(viewers_json(next.viewers)), id, operation_json(operation)});
	});
}

//---- Discord

HideoutPort hideout_port(HideoutDiscord discord) {
	const auto shared = std::make_shared<const HideoutDiscord>(std::move(discord));
	HideoutPort out;
	out.approvers = [shared] {
		auto candidates = shared->roster();
		std::erase(candidates, shared->guild->bot_user_id());
		return present_members(*shared->guild, candidates);
	};
	out.provision = [shared](const Hideout& room, bool may_create) -> std::optional<HideoutPort::Room> {
		const auto& guild = *shared->guild;
		const auto found = [&](const std::string& channel_id, bool created) {
			return HideoutPort::Room{channel_id, [shared, channel_id, id = room.id, created] { return send_guidance(*shared->guild, channel_id, id, created); }};
		};
		if (room.channel_id) {
			const auto channel = text_channel(guild, *room.channel_id);
			return channel ? std::optional(found(channel->id, false)) : std::nullopt;
		}
		std::vector<std::string> viewers;
		for (const auto& viewer : room.viewers) viewers.push_back(viewer.id);
		const auto bot_id = guild.bot_user_id();
		if (may_create) {
			const auto category = ensure_category(guild, bot_id, shared->category, kHideoutCategory);
			return found(create_closed(guild, bot_id, category, channel_name(room), viewers, "hideout opened").id, true);
		}
		const auto channel = find_created(guild, shared->category.get(), room);
		if (!channel) return std::nullopt;
		guild.replace_overwrites(channel->id, closed_overwrites(guild.id(), bot_id, viewers), "hideout recovered");
		return found(channel->id, false);
	};
	out.apply = [shared](const std::string& channel_id, const HideoutOperation& operation) -> std::string {
		const auto& guild = *shared->guild;
		const auto channel = text_channel(guild, channel_id);
		if (!channel) return "channel_missing";
		if (operation.action == "close") {
			lock_channel(guild, *channel, guild.bot_user_id(), shared->log);
		} else if (operation.action == "invite") {
			if (present_members(guild, {operation.user_id}).empty()) return "member_missing";
			grant_viewer(guild, *channel, operation.user_id, "hideout invitation");
		} else if (std::any_of(channel->overwrites.begin(), channel->overwrites.end(), [&](const teams::Overwrite& o) { return o.id == operation.user_id; })) {
			guild.delete_overwrite(channel->id, operation.user_id, "hideout viewer removed");
		}
		return "applied";
	};
	return out;
}

//---- 流れ

std::optional<std::string> HideoutService::start(const std::string& id, const std::string& requester_id) {
	const std::lock_guard lock(mutex_);
	bool may_create = false;
	if (!store_.find(id)) {
		std::vector<Viewer> viewers = {{requester_id, "requester"}};
		for (const auto& approver : port_.approvers()) {
			if (approver != requester_id) viewers.push_back({approver, "approver"});
		}
		may_create = store_.create(id, guild_id_, requester_id, viewers);
	}
	const auto room = store_.find(id);
	if (!room || room->guild_id != guild_id_ || room->requester_id != requester_id) return std::nullopt;
	return provision(*room, may_create);
}

std::optional<std::string> HideoutService::operate(const std::string& channel_id, const std::string& actor_id, const HideoutOperation& operation) {
	const std::lock_guard lock(mutex_);
	auto room = store_.find_by_channel(guild_id_, channel_id);
	if (!room) return "not_found";
	if (auto refused = refuse_operation(*room, actor_id, operation)) return refused;
	if (room->pending) {
		//前の変更が途中で止まっている。先に済ませる
		const bool same = *room->pending == operation;
		const auto error = apply(*room, HideoutOperation(*room->pending));
		if (same || error == "channel_missing") return error;
		room = store_.find_by_channel(guild_id_, channel_id);
		if (!room) return "not_found";
		if (auto refused = refuse_operation(*room, actor_id, operation)) return refused;
	}
	if (!store_.begin(room->id, operation)) return "busy";
	return apply(*room, operation);
}

void HideoutService::recover() {
	std::vector<Hideout> rooms;
	{
		const std::lock_guard lock(mutex_);
		rooms = store_.needs_recovery(guild_id_);
	}
	for (const auto& listed : rooms) {
		const std::lock_guard lock(mutex_);
		bool recovered = false;
		try {
			const auto room = store_.find(listed.id);
			if (!room) continue;
			if (room->status == "provisioning") recovered = provision(*room, false).has_value();
			else recovered = !room->pending || !apply(*room, HideoutOperation(*room->pending));
		} catch (const std::exception&) {
			//控えは残るので次に続ける。部屋の中身を出さないよう、理由は書かない
		}
		if (!recovered && log_) log_("hideout recovery incomplete request=" + listed.id);
	}
}

std::optional<std::string> HideoutService::provision(const Hideout& room, bool may_create) {
	if (room.status != "provisioning") return room.channel_id;
	const auto found = port_.provision(room, may_create);
	if (!found) return std::nullopt;
	store_.bind_channel(room.id, found->channel_id);
	store_.open(room.id, found->send_guidance());
	return found->channel_id;
}

std::optional<std::string> HideoutService::apply(const Hideout& room, const HideoutOperation& operation) {
	if (!room.channel_id) return "channel_missing";
	const auto result = port_.apply(*room.channel_id, operation);
	if (result == "channel_missing") return result;
	store_.finish(room.id, operation, result == "applied" ? applied(room, operation) : room);
	return result == "applied" ? std::nullopt : std::optional(result);
}

//---- /hideout

namespace {

const std::map<std::string, std::string> kErrors = {
	{"not_found", "このチャンネルは個人相談の部屋ではありません。"},
	{"not_ready", "この相談の準備がまだ終わっていません。"},
	{"closed", "この相談は終了しています。"},
	{"not_allowed", "この操作は相談者本人と権限者だけが行えます。"},
	{"cannot_remove_requester", "相談者本人は閲覧者から外せません。"},
	{"busy", "別の操作を処理中です。時間をおいてお試しください。"},
	{"channel_missing", "個人相談のチャンネルが見つかりません。"},
	{"member_missing", "そのユーザーはこのサーバーに在籍していません。"},
};
const std::map<std::string, std::string> kConfirmations = {
	{"invite", "閲覧者に加えました。"},
	{"remove", "閲覧者から外しました。"},
	{"close", "相談を終了しました。この部屋は閲覧専用で残ります。"},
};

Json subcommand(const char* name, const char* description, const char* user = nullptr) {
	Json out{{"type", 1}, {"name", name}, {"description", description}};
	if (user) out["options"] = Json::array({Json{{"type", 6}, {"name", "user"}, {"description", user}, {"required", true}}});
	return out;
}

std::string answer(HideoutService& service, const notify::InteractionContext& context, const std::string& action) {
	if (action == "start") {
		const auto id = service.start(context.id, context.user_id);
		return id ? "<#" + *id + "> に個人相談の部屋を作りました。" : "個人相談の部屋を確認できませんでした。運用担当に確認してください。";
	}
	HideoutOperation operation{action};
	if (action != "close") {
		for (const auto& option : context.options.at(0).value("options", Json::array())) {
			if (org::text_of(option, "name") == "user") operation.user_id = org::text_of(option, "value").value_or("");
		}
		if (!notify::is_snowflake(operation.user_id)) return "指定された個人相談の操作は使えません。";
		const auto users = context.resolved.value("users", Json::object());
		if (users.contains(operation.user_id) && users.at(operation.user_id).value("bot", false)) return "Bot の閲覧権限は変更できません。";
	}
	const auto refused = service.operate(context.channel_id, context.user_id, operation);
	return refused ? kErrors.at(*refused) : kConfirmations.at(action);
}

} // namespace

notify::SlashCommand hideout_command(HideoutService& service, std::function<bool(std::function<void()>)> post, std::function<void(const std::string&)> log) {
	notify::SlashCommand out;
	out.name = "hideout";
	out.description = "講師・スタッフと個人相談する";
	out.options = Json::array({subcommand("start", "非公開の個人相談部屋を作る"), subcommand("invite", "個人相談の閲覧者に加える", "招待する人"),
		subcommand("remove", "個人相談の閲覧者から外す", "外す人"), subcommand("close", "個人相談を終了し、閲覧専用にする")});
	out.guild_only = true;
	out.defer = true;
	out.post = [post = std::move(post)](const notify::InteractionContext&, std::function<void()> job) { return post(std::move(job)); };
	out.run = [&service, log = std::move(log)](const notify::InteractionContext& context) -> notify::InteractionReply {
		const auto action = context.options.empty() ? std::string() : org::text_of(context.options.at(0), "name").value_or("");
		if (action != "start" && !kConfirmations.contains(action)) return {"指定された個人相談の操作は使えません。"};
		try {
			return {answer(service, context, action)};
		} catch (const std::exception&) {
			if (log) log("hideout " + action + " failed interaction=" + context.id);
			return {action == "start" ? "個人相談の部屋の作成を確認できませんでした。Bot の権限を運用担当に確認してください。"
			                          : "権限の変更を確認できませんでした。Bot の権限を確認してからお試しください。"};
		}
	};
	return out;
}

} // namespace concordia::private_rooms
