// Domain: chat-platforms
// P9 の 3 段め (計画の決定 61): チームの置き場・役職の付け外し・目標の告知・カード・管理の操作面が TS 版 (native/parity/tools/team_discord.mjs) と同じか。
// Discord は期待値と同じ状態を REST の形で返す偽物。守り・管理の操作面のボタン・子会社の扱いは C++ 版のテストで見る。
#include "http/org_routes.hpp"
#include "org/registry.hpp"
#include "settings_support.hpp"
#include "teams/commands.hpp"
#include "teams/goal.hpp"
#include "teams/panel.hpp"
#include "teams/surfaces.hpp"

#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <chrono>
#include <thread>

using namespace concordia;
using namespace concordia::test;

namespace {

constexpr std::int64_t kNow = 1798070400000;

std::string id(int n) { return std::to_string(100000000000000000LL + n); }
std::string team(int n) { return "team_" + std::string(32, static_cast<char>('0' + n)); }

//Discord の REST の偽物。状態は期待値の道具の FakeGuild と同じ形
struct FakeDiscord {
	std::mutex mutex;
	Json state;
	Json fail = Json::object();
	std::vector<Json> messages;
	std::vector<std::string> writes;	//置き場へ書いた回数を見る
	int next_id = 900;
	int message_count = 0;

	Json* find(const char* list, const std::string& wanted) {
		for (auto& row : state.at(list)) {
			if (row.at("id") == wanted) return &row;
		}
		return nullptr;
	}
	static lapilli::http::ClientResponse answer(int status, const Json& body) {
		lapilli::http::ClientResponse out;
		out.status = status;
		out.body = body.is_null() ? "" : lapilli::json::stringify(body);
		return out;
	}
	static lapilli::http::ClientResponse error(int status, const Json& code) { return answer(status, Json{{"message", "x"}, {"code", code}}); }

	Json channel_json(const Json& row) const {
		auto out = row;
		out["guild_id"] = state.at("id");
		out["permission_overwrites"] = row.at("overwrites");
		out.erase("overwrites");
		return out;
	}
	static Json member_json(const Json& row) {
		const auto get = [&](const char* name) { return row.value(name, Json(nullptr)); };
		return Json{{"nick", get("nick")}, {"roles", row.at("roles")}, {"user", Json{{"id", row.at("id")}, {"username", row.at("username")}, {"global_name", get("global_name")}}}};
	}
	std::string channel_name(const Json& channel_id) {
		for (const auto& row : state.at("channels")) {
			if (row.at("id") == channel_id) return row.at("name").get<std::string>();
		}
		return {};
	}

	lapilli::http::ClientResponse send(const std::string& channel_id, const Json& body) {
		Json seen{{"channel", channel_name(channel_id)}, {"roles", Json::array()}};
		for (const char* key : {"embeds", "content", "components", "nonce"}) {
			if (body.contains(key)) seen[key] = body.at(key);
		}
		if (body.contains("allowed_mentions")) {
			seen["parse"] = body.at("allowed_mentions").at("parse");
			seen["roles"] = body.at("allowed_mentions").value("roles", Json::array());
		}
		messages.push_back(seen);
		return answer(200, Json{{"id", id(5000 + ++message_count)}, {"channel_id", channel_id}, {"author", Json{{"id", state.at("bot_id")}}},
			{"content", fail.contains("garble") ? Json("x") : body.value("content", Json(""))}, {"mention_everyone", false}, {"mentions", Json::array()}, {"mention_roles", seen.at("roles")}});
	}

	lapilli::http::ClientResponse handle(const lapilli::http::ClientRequest& request) {
		const std::lock_guard lock(mutex);
		const auto target = request.url.substr(notify::kDiscordApiBase.size());
		const auto path = target.substr(0, target.find('?'));
		const auto parts = lapilli::text::split(path.substr(1), '/');
		const auto guild = "/guilds/" + state.at("id").get<std::string>();
		const auto body = request.body.empty() ? Json(nullptr) : lapilli::json::parse(request.body);
		const auto& method = request.method;
		const auto failing = [&](const std::string& op) { return fail.contains(op); };
		const auto failure = [&](const std::string& op) { return error(fail.at(op).at(0).get<int>(), fail.at(op).at(1)); };
		if (method != "GET") writes.push_back(method + " " + path);
		if (path == "/users/@me") return answer(200, Json{{"id", state.at("bot_id")}});
		if (path == guild) return failing("roles") ? failure("roles") : answer(200, Json{{"id", state.at("id")}, {"owner_id", state.at("owner_id")}, {"roles", state.at("roles")}});
		if (path == guild + "/roles") {
			state["roles"].push_back(Json{{"id", id(next_id++)}, {"name", body.at("name")}, {"permissions", body.at("permissions")}, {"position", 1}});
			return answer(200, state["roles"].back());
		}
		if (path == guild + "/members") {
			if (failing("list")) return failure("list");
			Json out = Json::array();
			for (const auto& row : state.at("members")) out.push_back(member_json(row));
			return answer(200, out);
		}
		if (path.starts_with(guild + "/members/")) {
			auto* member = find("members", parts[3]);
			if (parts.size() == 4) {
				if (failing("member:" + parts[3])) return failure("member:" + parts[3]);
				return member ? answer(200, member_json(*member)) : error(404, 10007);
			}
			if (failing("change")) return failure("change");
			auto& roles = member->at("roles");
			if (method == "PUT") roles.push_back(parts[5]);
			else roles.erase(std::remove(roles.begin(), roles.end(), Json(parts[5])), roles.end());
			return answer(204, nullptr);
		}
		if (path == guild + "/channels") {
			if (method == "POST") {
				auto name = body.at("name").get<std::string>();
				if (body.at("type") == 0) name = teams::channel_name_key(name);
				state["channels"].push_back(Json{{"id", id(next_id++)}, {"type", body.at("type")}, {"name", name}, {"parent_id", body.value("parent_id", Json(nullptr))},
					{"overwrites", body.value("permission_overwrites", Json::array())}});
				return answer(201, channel_json(state["channels"].back()));
			}
			Json out = Json::array();
			for (const auto& row : state.at("channels")) out.push_back(channel_json(row));
			return answer(200, out);
		}
		if (parts[0] != "channels") return error(404, 0);
		auto* channel = find("channels", parts[1]);
		if (!channel) return error(404, 10003);
		if (parts.size() == 2) {
			if (method == "PATCH") (*channel)["name"] = body.at("name");
			return answer(200, channel_json(*channel));
		}
		if (parts[2] == "messages") return failing("send") ? failure("send") : parts.size() == 3 ? send(parts[1], body) : answer(failing("edit") ? 404 : 200, Json{{"id", parts[3]}});
		//permissions
		auto& overwrites = channel->at("overwrites");
		overwrites.erase(std::remove_if(overwrites.begin(), overwrites.end(), [&](const Json& o) { return o.at("id") == parts[3]; }), overwrites.end());
		if (method == "PUT") {
			auto next = body;
			next["id"] = parts[3];
			overwrites.push_back(next);
		}
		return answer(204, nullptr);
	}
};

//期待値と同じ形の置き場の写し
Json snapshot(const Json& state) {
	const auto name_of = [&](const Json& channel_id) {
		for (const auto& row : state.at("channels")) {
			if (row.at("id") == channel_id) return row.at("name");
		}
		return Json(nullptr);
	};
	std::vector<std::string> rows;
	for (const auto& c : state.at("channels")) {
		auto overwrites = c.at("overwrites").get<std::vector<Json>>();
		std::sort(overwrites.begin(), overwrites.end(), [](const Json& a, const Json& b) { return a.at("id") < b.at("id"); });
		//鍵の順を揃える
		rows.push_back(nlohmann::json::parse(Json{{"type", c.at("type")}, {"name", c.at("name")}, {"parent", name_of(c.at("parent_id"))}, {"overwrites", overwrites}}.dump()).dump());
	}
	std::sort(rows.begin(), rows.end());
	return rows;
}
Json sorted_channels(const Json& channels) {
	std::vector<std::string> rows;
	for (const auto& c : channels) rows.push_back(nlohmann::json::parse(c.dump()).dump());
	std::sort(rows.begin(), rows.end());
	return rows;
}

std::string without_id(std::string text, const std::string& channel_id) {
	for (auto at = text.find(channel_id); at != std::string::npos; at = text.find(channel_id)) text.replace(at, channel_id.size(), "CHANNEL");
	return text;
}

struct Fixture {
	Json data = load_fixture("team_discord.json");
	TempDb files;
	std::shared_ptr<FakeDiscord> discord = std::make_shared<FakeDiscord>();
	int issued = 0;
	std::unique_ptr<org::Store> store;
	std::unique_ptr<notify::DiscordConfigRepository> config;
	std::unique_ptr<teams::TeamDiscord> teams_runtime;
	std::vector<std::string> logs;
	std::mutex logs_mutex;
	http::OrgRouteDeps deps;
	http::RequestContext context;
	std::string remote = "127.0.0.1";

	Fixture() {
		discord->state = data.at("guild");
		auto db = files.open();
		org::ensure_schema(db);
		db.exec("CREATE TABLE staff_members(platform TEXT, platform_user_id TEXT, display_name TEXT, role TEXT, first_seen_at INTEGER, last_seen_at INTEGER, updated_at INTEGER)");
		for (const auto& sql : data.at("seed")) db.exec(sql.get<std::string>());
		store = std::make_unique<org::Store>(std::move(db));
		auto config_db = files.open();
		notify::ensure_discord_config_schema(config_db);
		config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
		teams::RuntimeDeps runtime;
		runtime.store = store.get();
		runtime.clock = {[] { return kNow; }, [this] { return "u" + std::to_string(++issued); }};
		runtime.config = config.get();
		runtime.viewers = [] { return viewers(); };
		runtime.guild_for = [this](const std::optional<std::string>& subsidiary_id) { return subsidiary_id ? std::nullopt : std::optional(guild()); };
		runtime.log = [this](const std::string& message) {
			const std::lock_guard lock(logs_mutex);
			logs.push_back(message);
		};
		deps.clock = runtime.clock;
		teams_runtime = std::make_unique<teams::TeamDiscord>(std::move(runtime));
		deps.org_mode = true;
		deps.store = store.get();
		deps.team_discord = teams_runtime.get();
		context.admin_actor = web_sso::AdminActor::Allowed;
	}
	~Fixture() { teams_runtime->stop(); }

	static teams::ManagementViewers viewers() { return {id(51), id(59), id(60)}; }
	[[nodiscard]] teams::Guild guild() const {
		return {std::make_shared<const notify::DiscordRest>(notify::DiscordRestConfig{.api_base = std::string(notify::kDiscordApiBase), .token = "t"},
					[d = discord](const lapilli::http::ClientRequest& request) { return d->handle(request); }), id(1)};
	}
	void sql(const std::string& text) {
		store->write([&](org::Tx& tx) { return tx.exec(text); });
	}
	std::string layout(const std::string& team_id) {
		try {
			teams::ensure_team_layout(*store, deps.clock, guild(), team_id, viewers());
			return {};
		} catch (const std::exception& error) {
			return error.what();
		}
	}
	//列の仕事が count 通を送り終えるまで待って取り出す
	Json take(std::size_t count) {
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (std::chrono::steady_clock::now() < until) {
			{
				const std::lock_guard lock(discord->mutex);
				if (discord->messages.size() >= count) break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		const std::lock_guard lock(discord->mutex);
		Json out = discord->messages;
		discord->messages.clear();
		return out;
	}
	void set_fail(const Json& fail) {
		const std::lock_guard lock(discord->mutex);
		discord->fail = fail;
	}
	std::string channel(const std::string& name) {
		const std::lock_guard lock(discord->mutex);
		for (const auto& row : discord->state.at("channels")) {
			if (row.at("name") == name && row.at("parent_id") == id(70)) return row.at("id").get<std::string>();
		}
		return id(71);
	}
	std::pair<int, Json> post(const std::string& target, const Json& body, const std::string& method = "POST") {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.target = request.path = target;
		if (!body.is_null()) request.body = body.dump();
		request.remote_address = remote;
		const auto response = http::handle_org(deps, request, context).value();
		return {response.status, lapilli::json::parse(response.body)};
	}
	//期待値の置き場まで進める
	void provision() {
		for (const auto& layout_step : data.at("layouts")) run_layout(layout_step);
	}
	int layouts_run = 0;
	bool run_layout(const Json& expected) {
		if (++layouts_run == 3) {
			sql("UPDATE teams SET settings_json = json_set(settings_json, '$.discord_role_names', json('[\"Dev\",\"Lead\"]')) WHERE id = '" + team(1) + "'");
			const std::lock_guard lock(discord->mutex);
			auto& channels = discord->state["channels"];
			for (auto& c : channels) {
				if (c.at("name") == "管理" && c.at("parent_id") == id(70)) {
					c["overwrites"] = Json::array({Json{{"id", id(1)}, {"type", 0}, {"allow", "1024"}, {"deny", "0"}}, Json{{"id", id(21)}, {"type", 0}, {"allow", "3072"}, {"deny", "0"}},
						Json{{"id", id(53)}, {"type", 1}, {"allow", "1024"}, {"deny", "0"}}, Json{{"id", id(51)}, {"type", 1}, {"allow", "2048"}, {"deny", "1024"}}});
				}
			}
			channels.erase(std::remove_if(channels.begin(), channels.end(), [](const Json& c) { return c.at("name") == "サウンド" && c.at("parent_id") == id(70); }), channels.end());
		}
		const auto error = layout(expected.at("team").get<std::string>());
		bool ok = same(error.empty() ? Json(nullptr) : Json(error), expected.at("error"), "layout error");
		ok = same(snapshot(discord->state), sorted_channels(expected.at("channels")), "channels") && ok;
		Json surfaces = Json::array();
		for (const auto& row : store->read([&](org::Tx& tx) { return tx.query("SELECT surface, channel_id FROM team_surfaces WHERE team_id = ? ORDER BY surface", {expected.at("team")}); })) {
			surfaces.push_back(Json::array({row.at("surface"), discord->channel_name(row.at("channel_id"))}));
		}
		ok = same(surfaces, expected.at("surfaces"), "surfaces") && ok;
		Json roles = Json::array();
		for (const auto& role : discord->state.at("roles")) roles.push_back(role.at("name"));
		ok = same(roles, expected.at("roles"), "roles") && ok;
		if (layouts_run == 3) {
			sql("UPDATE teams SET settings_json = json_set(settings_json, '$.discord_role_names', json('[\"Dev\",\"Lead\",\"Loud\",\"Twice\",\"High\",\"Gone\"]')) WHERE id = '" + team(1) + "'");
		}
		return ok;
	}
	std::string command(const Json& step) {
		const bool goal = step.at("command") == "team-goal";
		const auto run_now = [](std::function<void()> job) {
			job();
			return true;
		};
		const auto command = goal ? teams::team_goal_command(*teams_runtime, run_now) : teams::team_role_command(*teams_runtime, run_now);
		notify::InteractionContext interaction;
		interaction.user_id = step.at("actor").get<std::string>();
		interaction.guild_id = step.at("guild").get<std::string>();
		interaction.channel_id = channel(step.at("channel").get<std::string>());
		interaction.member_permissions = step.at("manage") == true ? teams::permission::manage_roles : 0;
		for (const auto& [name, value] : step.at("options").items()) interaction.options.push_back(Json{{"name", name}, {"value", value}});
		const auto refused = command.guard(interaction);
		return without_id(refused ? refused->content : command.run(interaction).content, interaction.channel_id);
	}
};

} // namespace

LAPILLI_TEST("チームのカテゴリ・面・権限・役職・追加のチャンネルは TS 版と同じ形に揃う") {
	Fixture f;
	for (const auto& expected : f.data.at("layouts")) LAPILLI_CHECK(f.run_layout(expected));
	//同じなら何も書かない
	f.sql("UPDATE teams SET settings_json = json_set(settings_json, '$.discord_role_names', json('[\"Dev\"]')) WHERE id = '" + team(1) + "'");
	f.discord->writes.clear();
	LAPILLI_CHECK_EQ(f.layout(team(1)), std::string());
	LAPILLI_CHECK(f.discord->writes.empty());
}

LAPILLI_TEST("役職の付け外し・目標の告知・報告カード・監査カードは TS 版と同じ") {
	Fixture f;
	f.provision();
	for (const auto& step : f.data.at("steps")) {
		f.set_fail(step.value("fail", Json::object()));
		std::string what;
		if (step.contains("http")) {
			const auto target = step.at("http").get<std::string>();
			what = target + " " + step.at("body").dump().substr(0, 200);
			const auto [status, body] = f.post("/v1/teams" + target, step.at("body"));
			LAPILLI_CHECK_EQ(status, step.at("status").get<int>());
			LAPILLI_CHECK(same(body, step.at("answer"), what));
		} else if (step.contains("command")) {
			what = step.at("command").get<std::string>() + " " + step.at("options").dump();
			LAPILLI_CHECK(same(f.command(step), step.at("content"), what));
			//目標の登録が 2 つのチームに重なっているとき (最後の手順の前に期待値の道具が足す)
			if (step.at("options").value("key", Json("")) == "k-5") {
				f.sql("INSERT INTO team_surfaces(team_id, surface, channel_id) SELECT '" + team(3) + "', '目標', channel_id FROM team_surfaces WHERE team_id = '" + team(1) + "' AND surface = '目標'");
			}
		} else {
			const auto& audit = step.at("audit");
			what = audit.dump();
			const auto event = audit.at("eventId").get<std::string>();
			const auto card = audit.at("kind") == "created" ? teams::created_card(event, *org::find_team(*f.store, team(1), false))
															 : teams::changed_card(event, team(1), audit.at("fields").get<std::vector<std::string>>());
			teams::post_audit_card(*f.store, f.deps.clock, f.guild(), card, [](const std::string&) {});
		}
		auto sent = f.take(step.at("messages").size());
		auto wanted = step.at("messages");
		//監査 ID は実行ごとに違う
		for (auto* list : {&sent, &wanted}) {
			for (auto& message : *list) {
				if (!message.contains("embeds")) continue;
				if (auto& embed = message["embeds"][0]; embed.contains("footer")) embed["footer"] = "監査 ID";
			}
		}
		LAPILLI_CHECK(same(sent, wanted, "messages of " + what));
	}
	Json audits = Json::array();
	for (const auto& row : f.store->read([](org::Tx& tx) {
			 return tx.query("SELECT a.team_id, a.guild_id, a.actor, a.role_id, a.action, a.dry_run, a.error, o.discord_user_id, o.status, o.reason FROM team_role_assignment_audits a "
							 "LEFT JOIN team_role_assignment_outcomes o ON o.audit_id = a.id ORDER BY a.rowid, o.rowid");
		 })) {
		audits.push_back(row);
	}
	LAPILLI_CHECK(same(audits, f.data.at("audits"), "audits"));
	Json announcements = Json::array();
	for (const auto& row : f.store->read([](org::Tx& tx) { return tx.query("SELECT team_id, request_key, message_id FROM team_goal_announcements ORDER BY rowid"); })) announcements.push_back(row);
	LAPILLI_CHECK(same(announcements, f.data.at("announcements"), "announcements"));
	Json members = Json::array();
	for (const auto& member : f.discord->state.at("members")) {
		auto roles = member.at("roles").get<std::vector<std::string>>();
		std::sort(roles.begin(), roles.end());
		members.push_back(Json{{"id", member.at("id")}, {"roles", roles}});
	}
	LAPILLI_CHECK(same(members, f.data.at("members"), "members"));
}

LAPILLI_TEST("管理の操作面の形とボタンの ID は TS 版と同じ") {
	const auto data = load_fixture("team_discord.json");
	for (const auto& expected : data.at("panels")) {
		LAPILLI_CHECK(same(teams::render_team_panel(expected.at("teams").get<std::vector<Json>>()), expected.at("panel"), "panel"));
	}
	for (const auto& expected : data.at("controls")) {
		const auto control = teams::parse_panel_control(expected.at("custom").get<std::string>());
		const auto actual = control ? Json{{"action", control->suspend ? "suspend" : "resume"}, {"teamId", control->team_id}} : Json(nullptr);
		LAPILLI_CHECK(same(actual, expected.at("control"), expected.at("custom").dump()));
	}
}

LAPILLI_TEST("操作面のボタンは役職のある人だけが使え、変えたときだけ知らせて操作面を書き直す") {
	Fixture f;
	f.provision();
	f.config->set("team_admin_channel_id", id(71));
	f.config->set("team_admin_panel_message_id", id(4000));
	std::string reply;
	teams::PanelButtonDeps deps{f.teams_runtime.get(), id(1), [](const std::string& user) { return user == id(50); }, {}};
	deps.responder.callback = [&](const notify::ComponentInteraction&, const Json& body) {
		LAPILLI_CHECK(body.at("data").at("flags") == 64);
		reply = body.at("data").at("content").get<std::string>();
	};
	notify::ComponentInteraction press;
	press.guild_id = id(1);
	press.user_id = id(51);
	press.custom_id = "test:merge:1";
	LAPILLI_CHECK(!teams::handle_panel_component(press, deps));
	press.custom_id = "teamadm:suspend:" + team(1);
	LAPILLI_CHECK(teams::handle_panel_component(press, deps));
	LAPILLI_CHECK(reply.find("session_end 権限") != std::string::npos);
	press.user_id = id(50);
	press.guild_id = id(2);
	teams::handle_panel_component(press, deps);
	LAPILLI_CHECK_EQ(reply, std::string(notify::kInteractionOutsideGuild));
	press.guild_id = id(1);
	f.set_fail(Json{{"edit", true}});	//覚えている投稿は消えている
	teams::handle_panel_component(press, deps);
	LAPILLI_CHECK_EQ(reply, std::string("⏸ **Core Team** を一時停止しました。定時ジョブ (朝礼・定例・issue scout・タスク整理) の対象から外れます。"));
	const auto sent = f.take(2);
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{2});
	LAPILLI_CHECK(sent.at(0).at("embeds").at(0).at("title") == "チーム管理");
	LAPILLI_CHECK(sent.at(1).at("embeds").at(0).at("description") == "Fields: suspended_at");
	LAPILLI_CHECK(f.config->get("team_admin_panel_message_id") != id(4000));
	teams::handle_panel_component(press, deps);	//もう止まっている
	press.custom_id = "teamadm:resume:" + team(3);	//子会社のチーム
	teams::handle_panel_component(press, deps);
	LAPILLI_CHECK_EQ(reply, std::string("このチームは既に存在しません。"));
	LAPILLI_CHECK(f.take(0).empty());
}

LAPILLI_TEST("チームを作る・変えると置き場と監査カードが続き、守りと旗は口ごとに違う") {
	Fixture f;
	const Json created{{"name", "New"}, {"slug", "new"}};
	LAPILLI_CHECK_EQ(f.post("/v1/teams", created).first, 503);	//org_write_disabled
	f.deps.write_enabled = true;
	const auto [status, body] = f.post("/v1/teams", created);
	LAPILLI_CHECK_EQ(status, 201);
	const auto new_id = body.at("team").at("id").get<std::string>();
	LAPILLI_CHECK(f.take(1).at(0).at("embeds").at(0).at("description") == "`New` (new)");
	LAPILLI_CHECK(teams::surface_channel(*f.store, new_id, "AI通知").has_value());
	LAPILLI_CHECK_EQ(f.post("/v1/teams/" + new_id, Json{{"name", "Newer"}, {"repos", Json::array({"a"})}}, "PATCH").first, 200);
	LAPILLI_CHECK(f.take(1).at(0).at("embeds").at(0).at("description") == "Fields: name, repos");
	LAPILLI_CHECK_EQ(f.discord->channel_name(org::find_team(*f.store, new_id, false)->at("discord_category_id")), std::string("Newer"));
	LAPILLI_CHECK_EQ(f.post("/v1/teams/" + new_id + "/resume", nullptr).first, 200);	//変わらないので知らせない
	LAPILLI_CHECK(f.take(0).empty());

	const Json card{{"kind", "meeting"}, {"title", "t"}, {"body", "b"}};
	f.context.admin_actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(f.post("/v1/teams/new/cards", card).first, 202);	//手元の道具はトークン無しで投げられる
	LAPILLI_CHECK_EQ(f.take(1).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.post("/v1/teams/" + new_id + "/role-assignments", nullptr).first, 401);
	f.remote = "192.0.2.1";
	LAPILLI_CHECK_EQ(f.post("/v1/teams/new/cards", card).first, 403);
	f.remote = "127.0.0.1";
	f.deps.team_discord = nullptr;
	LAPILLI_CHECK_EQ(f.post("/v1/teams/new/cards", card).second.at("error").get<std::string>(), std::string("team_discord_disabled"));
}
