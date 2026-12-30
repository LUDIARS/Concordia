// Domain: consultation
// 閉じたチャンネル (個人相談 /hideout・報告用) を TS 版の期待値 (parity/tools/private_rooms.mjs) と突き合わせる (計画の決定 65)。
#include "app/private_rooms_runtime.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/test/check.hpp>

#include <lapilli/text.hpp>

#include <algorithm>
#include <thread>

using namespace concordia;
using lapilli::json::Json;
using test::load_fixture;
using test::same;
using test::TempDb;

namespace {

//Discord の REST の偽物。状態は期待値の道具と同じ形
struct FakeDiscord {
	std::mutex mutex;
	Json state;
	Json fail = Json::object();
	int next_id = 900;

	std::string next() { return std::to_string(100000000000000000LL + next_id++); }
	static lapilli::http::ClientResponse answer(int status, const Json& body) {
		lapilli::http::ClientResponse out;
		out.status = status;
		out.body = body.is_null() ? "" : lapilli::json::stringify(body);
		return out;
	}
	static lapilli::http::ClientResponse error(int status, int code) { return answer(status, Json{{"message", "x"}, {"code", code}}); }
	bool failing(const char* op, const char* how) const { return fail.value(op, std::string()) == how; }
	void lose(const char* op) const {
		if (failing(op, "lost")) throw std::runtime_error("connection lost");
	}
	Json channel_json(const Json& row) const {
		return Json{{"id", row.at("id")}, {"type", row.at("type")}, {"name", row.at("name")}, {"parent_id", row.at("parent_id")}, {"guild_id", state.at("id")},
			{"permission_overwrites", row.at("overwrites")}};
	}
	static Json message_json(const Json& row) { return Json{{"id", row.at("id")}, {"author", Json{{"id", row.at("author")}}}, {"content", row.at("content")}}; }

	lapilli::http::ClientResponse handle(const lapilli::http::ClientRequest& request) {
		const std::lock_guard lock(mutex);
		const auto target = request.url.substr(notify::kDiscordApiBase.size());
		const auto question = target.find('?');
		const auto parts = lapilli::text::split(target.substr(1, question == std::string::npos ? question : question - 1), '/');
		const auto body = request.body.empty() ? Json(nullptr) : lapilli::json::parse(request.body);
		const auto& method = request.method;
		if (parts[0] == "users") return answer(200, Json{{"id", state.at("bot_id")}});
		if (parts[0] == "guilds" && parts[2] == "members") {
			const auto& members = state.at("members");
			if (std::find(members.begin(), members.end(), Json(parts[3])) == members.end()) return error(404, 10007);
			return answer(200, Json{{"roles", Json::array()}, {"user", Json{{"id", parts[3]}, {"username", "x"}}}});
		}
		if (parts[0] == "guilds" && method == "POST") {
			if (failing("create", "denied")) return error(403, 50013);
			state["channels"].push_back(Json{{"id", next()}, {"type", body.at("type")}, {"name", body.at("name")}, {"parent_id", body.value("parent_id", Json(nullptr))},
				{"overwrites", body.value("permission_overwrites", Json::array())}});
			if (body.at("type") == 0) lose("create");
			return answer(201, channel_json(state["channels"].back()));
		}
		if (parts[0] == "guilds") {
			Json out = Json::array();
			for (const auto& row : state.at("channels")) out.push_back(channel_json(row));
			return answer(200, out);
		}
		auto& channels = state.at("channels");
		const auto channel = std::find_if(channels.begin(), channels.end(), [&](const Json& row) { return row.at("id") == parts[1]; });
		if (channel == channels.end()) return error(404, 10003);
		if (parts.size() == 2) {
			if (method == "PATCH" && body.contains("name")) (*channel)["name"] = body.at("name");
			if (method == "PATCH" && body.contains("permission_overwrites")) (*channel)["overwrites"] = body.at("permission_overwrites");
			return answer(200, channel_json(*channel));
		}
		if (parts[2] == "messages") return method == "GET" ? answer(200, history(parts[1], target)) : send(parts[1], body);
		auto& overwrites = channel->at("overwrites");
		if (method == "PUT" && failing("overwrite", "denied")) return error(403, 50013);
		overwrites.erase(std::remove_if(overwrites.begin(), overwrites.end(), [&](const Json& o) { return o.at("id") == parts[3]; }), overwrites.end());
		if (method == "PUT") {
			auto entry = body;
			entry["id"] = parts[3];
			overwrites.push_back(entry);
		}
		return answer(204, nullptr);
	}
	Json history(const std::string& channel_id, const std::string& target) const {
		const auto at = target.find("before=");
		const auto before = at == std::string::npos ? std::string() : target.substr(at + 7);
		Json out = Json::array();
		const auto& rows = state.at("messages");
		for (auto it = rows.rbegin(); it != rows.rend() && out.size() < 100; ++it) {
			if (it->at("channel") == channel_id && (before.empty() || it->at("id").get<std::string>() < before)) out.push_back(message_json(*it));
		}
		return out;
	}
	lapilli::http::ClientResponse send(const std::string& channel_id, const Json& body) {
		if (failing("send", "denied")) return error(403, 50013);
		state["messages"].push_back(Json{{"id", next()}, {"channel", channel_id}, {"author", state.at("bot_id")}, {"content", body.at("content")},
			{"parse", body.at("allowed_mentions").at("parse")}, {"nonce", body.value("nonce", Json(nullptr))}, {"enforce", body.value("enforce_nonce", Json(nullptr))}});
		lose("send");
		return answer(200, message_json(state["messages"].back()));
	}
};

struct Fixture {
	Json data = load_fixture("private_rooms.json");
	TempDb files;
	std::shared_ptr<FakeDiscord> discord = std::make_shared<FakeDiscord>();
	std::int64_t now = 0;
	int issued = -1;
	std::unique_ptr<org::Store> rows;
	std::unique_ptr<notify::DiscordConfigRepository> config;
	std::shared_ptr<const teams::Guild> guild;
	std::unique_ptr<private_rooms::HideoutStore> store;
	std::unique_ptr<private_rooms::HideoutService> service;
	std::unique_ptr<private_rooms::ReportRooms> reports;
	std::vector<std::string> logs;

	Fixture() {
		discord->state = data.at("guild");
		guild = std::make_shared<const teams::Guild>(std::make_shared<const notify::DiscordRest>(notify::DiscordRestConfig{.api_base = std::string(notify::kDiscordApiBase), .token = "t"},
														 [d = discord](const lapilli::http::ClientRequest& request) { return d->handle(request); }),
			data.at("guild").at("id").get<std::string>());
		auto config_db = files.open();
		notify::ensure_discord_config_schema(config_db);
		config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
		for (const auto& [key, value] : data.at("config").items()) config->set(key, value.get<std::string>());
		auto db = files.open();
		private_rooms::ensure_hideout_schema(db);
		private_rooms::ensure_report_schema(db);
		rows = std::make_unique<org::Store>(std::move(db));
		store = std::make_unique<private_rooms::HideoutStore>(files.open());
		//TS 版は受け付けた知らせの ID にも uuid を引くので 1 つ飛ばす
		org::Clock clock{[this] { return now; }, [this] {
							 auto digits = std::to_string(issued += 2);
							 return "00000000-0000-4000-8000-" + std::string(12 - digits.size(), '0') + digits;
						 }};
		reports = std::make_unique<private_rooms::ReportRooms>(files.open(), clock);
		restart();
	}
	void restart() {
		private_rooms::HideoutDiscord port{guild, category("hideout_category_id"), [this] { return data.at("roster").get<std::vector<std::string>>(); }, log()};
		service = std::make_unique<private_rooms::HideoutService>(*store, private_rooms::hideout_port(std::move(port)), guild->id(), log());
	}
	std::function<void(const std::string&)> log() {
		return [this](const std::string& line) { logs.push_back(line); };
	}
	private_rooms::CategoryMemory category(const char* key, const char* fallback = nullptr) {
		return {[this, key, fallback] {
					auto id = config->get(key);
					return id || !fallback ? id : config->get(fallback);
				},
			[this, key](const std::string& id) { config->set(key, id); }};
	}
	void provision() { reports->provision_pending(*guild, category("private_category_id", "private_consult_category_id"), log()); }

	std::string command(const Json& step) {
		const auto command = private_rooms::hideout_command(*service, [](std::function<void()> job) { job(); return true; }, log());
		notify::InteractionContext context;
		context.id = step.at("id").get<std::string>();
		context.user_id = step.at("actor").get<std::string>();
		context.channel_id = step.at("channel").get<std::string>();
		Json options = Json::array();
		if (!step.at("user").is_null()) {
			options.push_back(Json{{"type", 6}, {"name", "user"}, {"value", step.at("user")}});
			context.resolved = Json{{"users", Json{{step.at("user").get<std::string>(), Json{{"bot", step.at("bot")}}}}}};
		}
		context.options = Json::array({Json{{"type", 1}, {"name", step.at("hideout")}, {"options", options}}});
		return command.run(context).content;
	}

	static Json channels_of(const Json& channels) {
		Json out = channels;
		for (auto& channel : out) {
			auto overwrites = channel.at("overwrites").get<std::vector<Json>>();
			std::sort(overwrites.begin(), overwrites.end(), [](const Json& a, const Json& b) { return a.at("id") < b.at("id"); });
			channel["overwrites"] = overwrites;
		}
		return out;
	}
	//手順の後の状態をすべて比べる
	bool matches(const Json& step) {
		const auto table = [&](const char* sql) { return Json(rows->read([&](org::Tx& tx) { return tx.query(sql); })); };
		auto reported = table("SELECT * FROM private_channels ORDER BY id");
		for (auto& row : reported) {
			if (row.at("error").is_string() && row.at("error") != "no viewers" && row.at("error") != "recorded channel is missing") row["error"] = "discord";
		}
		Json saved = Json::object();
		for (const char* key : {"private_consult_category_id", "private_category_id", "hideout_category_id"}) {
			if (const auto value = config->get(key)) saved[key] = *value;
		}
		bool ok = same(channels_of(discord->state.at("channels")), channels_of(step.at("channels")), "channels");
		ok = same(discord->state.at("messages"), step.at("messages"), "messages") && ok;
		ok = same(saved, step.at("config"), "config") && ok;
		ok = same(table("SELECT * FROM hideouts ORDER BY id"), step.at("hideouts"), "hideouts") && ok;
		return same(reported, step.at("reports"), "reports") && ok;
	}
	bool run(const Json& step) {
		if (step.contains("gone")) {
			auto& channels = discord->state["channels"];
			channels.erase(std::remove_if(channels.begin(), channels.end(), [&](const Json& c) { return c.at("id") == step.at("gone"); }), channels.end());
			return true;
		}
		if (step.contains("reopened")) {
			rows->write([&](org::Tx& tx) {
				return tx.exec("UPDATE private_channels SET status = 'pending', error = NULL, viewer_user_ids = ? WHERE id = ?", {lapilli::json::stringify(step.at("viewers")), step.at("reopened")});
			});
			return true;
		}
		now = step.at("at").get<std::int64_t>();
		discord->fail = step.value("fail", Json::object());
		bool ok = true;
		if (step.contains("hideout")) {
			ok = same(command(step), step.at("answer"), "answer");
		} else if (step.contains("recover")) {
			restart();
			service->recover();
		} else if (step.contains("provision")) {
			provision();
		} else {
			const auto [status, answer] = call("POST", "", lapilli::json::stringify(step.at("report")));
			ok = same(Json{{"status", status}, {"answer", answer}}, Json{{"status", step.at("status")}, {"answer", step.at("answer")}}, "report");
		}
		return matches(step) && ok;
	}

	web_sso::AdminActor actor = web_sso::AdminActor::Allowed;
	bool enabled = true;
	int requested = 0;
	std::pair<int, Json> call(const std::string& method, const std::string& rest, const std::string& body = {}) {
		http::PrivateChannelRouteDeps deps;
		if (enabled) deps = {reports.get(), [this] { return std::optional(data.at("admin").get<std::string>()); }, [this] { ++requested; }};
		lapilli::http::ServerRequest request;
		request.method = method;
		request.target = request.path = "/v1/discord/private-channels" + rest;
		request.body = body;
		request.remote_address = "127.0.0.1";
		http::RequestContext context;
		context.admin_actor = actor;
		const auto response = http::handle_private_channels(deps, request, context);
		if (!response) return {0, nullptr};
		return {response->status, lapilli::json::parse(response->body)};
	}
};

} // namespace

LAPILLI_TEST("個人相談と報告用のチャンネルは、途中で止まっても TS 版と同じ状態になる") {
	Fixture f;
	int index = 0;
	for (const auto& step : f.data.at("steps")) {
		const bool ok = f.run(step);
		if (!ok) std::cerr << "step " << index << "\n";
		LAPILLI_CHECK(ok);
		++index;
	}
	for (const auto& view : f.data.at("views")) {
		const auto [status, answer] = f.call("GET", "/" + view.at("target").get<std::string>());
		LAPILLI_CHECK(status == view.at("status") && answer == view.at("answer"));
	}
	for (const auto& line : f.logs) LAPILLI_CHECK(line.find("最初の投稿") == std::string::npos && line.find("ここは個人相談") == std::string::npos);
}

LAPILLI_TEST("権限者の下限は有効な相談の受付部署の厳しい方") {
	const auto data = load_fixture("private_rooms.json");
	for (const auto& row : data.at("roles")) {
		std::vector<Json> departments;
		for (const auto& settings : row.at("settings")) departments.push_back(Json{{"settings_json", settings}});
		LAPILLI_CHECK_EQ(private_rooms::hideout_approver_role(departments), row.at("role").get<std::string>());
	}
}

LAPILLI_TEST("報告用の口は管理トークンで書き、切なら 503") {
	Fixture f;
	const std::string body = R"({"name":"x"})";
	LAPILLI_CHECK_EQ(f.call("POST", "", body).first, 202);
	LAPILLI_CHECK_EQ(f.requested, 1);
	f.actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(f.call("POST", "", body).first, 401);
	LAPILLI_CHECK_EQ(f.call("PUT", "", body).first, 0);
	f.actor = web_sso::AdminActor::Allowed;
	f.enabled = false;
	LAPILLI_CHECK_EQ(f.call("POST", "", body).first, 503);
	LAPILLI_CHECK_EQ(f.call("GET", "/prc_1").first, 503);
}

LAPILLI_TEST("組み立ては受け付けるとすぐチャンネルを作り、止めても待たせない") {
	Fixture f;
	app::PrivateRoomsDeps deps;
	deps.open_db = [&] { return f.files.open(); };
	deps.guild = f.guild;
	deps.clock = {shared::now_ms, shared::random_uuid};
	deps.roster = [] { return std::vector<std::string>{}; };
	deps.default_viewer = [&] { return std::optional(f.data.at("admin").get<std::string>()); };
	deps.log = [](const std::string&) {};
	app::PrivateRooms rooms(std::move(deps));
	rooms.start();
	const auto routes = rooms.routes();
	const auto created = routes.rooms->request(Json{{"name", "live"}}, routes.default_viewer());
	routes.requested();
	const auto id = created.view.at("id").get<std::string>();
	for (int i = 0; i < 1000 && routes.rooms->view(id)->at("status") == "pending"; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
	LAPILLI_CHECK_EQ(routes.rooms->view(id)->at("status"), "ready");
	rooms.stop();
	LAPILLI_CHECK_EQ(rooms.command().name, "hideout");
}

