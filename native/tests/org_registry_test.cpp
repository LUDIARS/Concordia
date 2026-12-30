// Domain: governance
// P9 の 1 段め、組織の登録簿 (計画の決定 59): 部署・チーム・子会社・依頼者メモの口とプロジェクトの割り当てに同じ手順を流して、
// 応答と表の形が TS 版 (native/parity/tools/org_registry.mjs) と同じかを見る。守り・旗・ソロ・壊れた設定は C++ 版のテストで見る。
#include "http/org_routes.hpp"
#include "http/project_code_routes.hpp"
#include "http/project_code_write_routes.hpp"
#include "shared/number_text.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

#include <cstdio>
#include <regex>

using namespace concordia;
using namespace concordia::test;

namespace {

lapilli::sqlite::Database memory() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return lapilli::sqlite::Database::open(":memory:", options);
}

//TS 版の表 (C++ 版は作らない) を、期待値の手順が使う分だけ作る
void ts_tables(lapilli::sqlite::Database& db) {
	db.exec("CREATE TABLE use_cases(id TEXT PRIMARY KEY, name TEXT, slug TEXT, format TEXT, work_mode TEXT, archived_at INTEGER, created_at INTEGER, updated_at INTEGER)");
	db.exec("CREATE TABLE delegation_templates(call_name TEXT, is_active INTEGER)");
}

using Answer = std::pair<int, std::string>;

struct Fixture {
	Json data = load_fixture("org_registry.json");
	std::int64_t now = 0;
	int issued = 0;
	shared::SecretBox secret = box();
	TempDb files;	//2 つの口が別の接続で同じ DB を見る。接続より後に消す (Windows は開いたままのファイルを消せない)
	std::unique_ptr<org::Store> store;
	std::unique_ptr<projects::ProjectCodesRepository> codes;
	http::OrgRouteDeps deps;
	http::ProjectCodeRouteDeps code_reads;
	http::ProjectCodeWriteDeps code_writes;
	web_sso::AdminActor actor = web_sso::AdminActor::Allowed;
	bool admin_viewer = false;
	std::string remote = "127.0.0.1";

	Fixture() {
		auto db = files.open();
		org::ensure_schema(db);
		ts_tables(db);
		projects::ensure_project_codes_schema(db);
		for (const auto& sql : data.at("seed")) db.exec(sql.get<std::string>());
		codes = std::make_unique<projects::ProjectCodesRepository>(files.open());
		store = std::make_unique<org::Store>(std::move(db));
		deps.org_mode = deps.write_enabled = true;
		deps.store = store.get();
		deps.secret_box = &secret;
		deps.clock = {[this] { return now; }, [this] {
			char text[37];
			std::snprintf(text, sizeof text, "00000000-0000-4000-8000-%012x", ++issued);
			return std::string(text);
		}};
		code_reads.repo = code_writes.repo = codes.get();
		code_reads.org = code_writes.org = store.get();
		code_writes.enabled = true;
		code_writes.now_ms = [this] { return now; };
	}

	std::optional<lapilli::http::ServerResponse> call(const std::string& method, const std::string& target, const std::string& body = {}) {
		lapilli::http::ServerRequest request;
		const auto mark = target.find('?');
		request.method = method;
		request.target = target;
		request.path = target.substr(0, mark);
		if (mark != std::string::npos) request.query = target.substr(mark + 1);
		request.body = body;
		request.remote_address = remote;
		http::RequestContext context;
		context.admin_actor = actor;
		context.viewer.is_admin = admin_viewer;
		if (auto org = http::handle_org(deps, request, context)) return org;
		if (auto written = http::handle_project_code_write(code_writes, request, context)) return written;
		return http::handle_project_codes(code_reads, request, context);
	}
	std::pair<int, std::string> error(const std::string& method, const std::string& target, const std::string& body = {}) {
		const auto response = call(method, target, body).value();
		return {response.status, lapilli::json::parse(response.body).value("error", std::string())};
	}
};

//ID を出た順の番号 n1, n2… と行き来させる (期待値と同じ数え方)
struct Numbers {
	std::vector<std::string> ids;
	std::string to_number(const std::string& text) {
		static const std::regex kId("([0-9a-f]{32}|[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})");
		std::string out;
		auto rest = text.cbegin();
		for (std::sregex_iterator it(text.begin(), text.end(), kId), end; it != end; ++it) {
			out.append(rest, (*it)[0].first);
			auto found = std::find(ids.begin(), ids.end(), it->str());
			if (found == ids.end()) found = ids.insert(ids.end(), it->str());
			out += "n" + std::to_string(found - ids.begin() + 1);
			rest = (*it)[0].second;
		}
		out.append(rest, text.cend());
		return out;
	}
	[[nodiscard]] std::string to_id(const std::string& text) const {
		static const std::regex kNumber("(dept_|team_|rp_|\\b)n([0-9]+)\\b");
		std::string out;
		auto rest = text.cbegin();
		for (std::sregex_iterator it(text.begin(), text.end(), kNumber), end; it != end; ++it) {
			out.append(rest, (*it)[0].first);
			out += (*it)[1].str() + ids.at(shared::require_integer<unsigned long>((*it)[2].str()) - 1);
			rest = (*it)[0].second;
		}
		out.append(rest, text.cend());
		return out;
	}
};

} // namespace

LAPILLI_TEST("組織の登録簿とプロジェクトの割り当ての応答は TS 版と同じ") {
	Fixture f;
	Numbers numbers;
	for (const auto& step : f.data.at("steps")) {
		f.now = step.at("at").get<std::int64_t>();
		const auto method = step.at("method").get<std::string>();
		const auto target = step.at("target").get<std::string>();
		//%20n1%20 の \b は 0 と n の間に無いので、先に区切る
		auto real = target;
		if (const auto at = real.find("%20n1%20"); at != std::string::npos) real = real.substr(0, at) + "%20" + numbers.to_id("n1") + "%20";
		else real = numbers.to_id(real);
		const auto response = f.call(method, real, step.contains("body") ? numbers.to_id(step.at("body").dump()) : "");
		LAPILLI_CHECK(response.has_value());
		if (!response) {
			std::cerr << "no answer: " << method << " " << target << "\n";
			continue;
		}
		auto actual = lapilli::json::parse(numbers.to_number(response->body));
		if (target == "/v1/project-codes/admin") {
			Json entries = Json::array();
			for (const auto& entry : actual.at("entries")) entries.push_back(Json{{"code", entry.at("code")}, {"teams", entry.at("teams")}, {"subsidiaries", entry.at("subsidiaries")}});
			actual["entries"] = std::move(entries);
		}
		if (actual.contains("project_code")) actual["project_code"] = Json{{"code", actual.at("project_code").at("code")}};
		LAPILLI_CHECK(same(Json{{"status", response->status}, {"response", actual}}, Json{{"status", step.at("status")}, {"response", step.at("response")}},
			method + " " + target + (step.contains("body") ? " " + step.at("body").dump() : "")));
	}
}

LAPILLI_TEST("作る表の列は TS 版の移行を全部当てた形と同じ") {
	auto db = memory();
	org::ensure_schema(db);
	org::ensure_schema(db);
	const auto expected = load_fixture("org_registry.json").at("tables");
	for (const auto& [table, columns] : expected.items()) {
		auto stmt = db.prepare("SELECT name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('" + table + "') ORDER BY cid");
		Json actual = Json::array();
		while (stmt.step()) {
			actual.push_back(Json{{"name", stmt.column_text(0)}, {"type", stmt.column_text(1)}, {"notnull", stmt.column_int64(2)},
				{"dflt_value", stmt.column_is_null(3) ? Json(nullptr) : Json(stmt.column_text(3))}, {"pk", stmt.column_int64(4)}});
		}
		LAPILLI_CHECK(same(actual, columns, table));
	}
}

LAPILLI_TEST("移行の済んでいない表には乗らない") {
	auto db = memory();
	db.exec("CREATE TABLE teams(id TEXT PRIMARY KEY, name TEXT)");
	bool refused = false;
	try {
		org::ensure_schema(db);
	} catch (const std::runtime_error&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
}

LAPILLI_TEST("ソロでは無い口、書くのは旗と管理者だけ、写していない口は渡す") {
	Fixture f;
	const std::string team = R"({"name":"a","slug":"a"})";
	LAPILLI_CHECK(f.call("POST", "/v1/teams", team)->status == 201);
	//同じ slug は TS 版では 500 になる。C++ 版は 409 で返す
	LAPILLI_CHECK(f.error("POST", "/v1/teams", team) == Answer(409, "team_slug_taken"));
	//写していない口は答えず、理由付きの 404 (http/not_ported_routes) に渡す
	for (const char* path : {"/v1/teamsters", "/v1/teams/a/cards", "/v1/subsidiaries/x/delegations", "/v1/subsidiaries/x/discord/guild", "/v1/subsidiaries/x/patrol-defaults"}) LAPILLI_CHECK(!f.call("GET", path));
	LAPILLI_CHECK(f.error("GET", "/v1/teams/a/cost") == Answer(503, "metrics_unavailable"));
	f.deps.write_enabled = false;
	LAPILLI_CHECK(f.call("POST", "/v1/teams", team)->status == 503);
	LAPILLI_CHECK(f.call("GET", "/v1/teams")->status == 200);
	f.deps.write_enabled = true;
	f.actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK(f.call("DELETE", "/v1/subsidiaries/x")->status == 401);
	LAPILLI_CHECK(f.call("GET", "/v1/teams")->status == 200);
	f.remote = "203.0.113.9";
	LAPILLI_CHECK(f.call("GET", "/v1/teams")->status == 403);
	LAPILLI_CHECK(f.call("GET", "/v1/requester-profiles")->status == 403);
	f.admin_viewer = true;
	LAPILLI_CHECK(f.call("GET", "/v1/teams")->status == 200);
	f.deps.org_mode = false;
	for (const char* path : {"/v1/teams", "/v1/departments", "/v1/requester-profiles", "/v1/subsidiaries"}) LAPILLI_CHECK(f.call("GET", path)->status == 404);
}

LAPILLI_TEST("子会社のトークンは暗号化して持ち、値を返さない") {
	Fixture f;
	const std::string body = R"({"name":"lab","bot_token":" secret-value ","projects":["A"]})";
	const auto created = f.call("POST", "/v1/subsidiaries", body).value();
	LAPILLI_CHECK(created.status == 201);
	LAPILLI_CHECK(created.body.find("secret-value") == std::string::npos);
	const auto subsidiary = lapilli::json::parse(created.body).at("subsidiary");
	LAPILLI_CHECK(subsidiary.at("bot_token_set") == true && subsidiary.at("app_token_set") == false);
	auto db = f.files.open();
	auto stmt = db.prepare("SELECT bot_token_enc FROM subsidiaries");
	const auto stored = stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); }).value();
	LAPILLI_CHECK(stored != "secret-value" && f.secret.decrypt(stored) == "secret-value");
	f.deps.secret_box = nullptr;
	LAPILLI_CHECK(f.call("POST", "/v1/subsidiaries", R"({"name":"lab2","bot_token":"x"})")->status == 503);
	LAPILLI_CHECK(f.call("POST", "/v1/subsidiaries", R"({"name":"lab3"})")->status == 201);
}

LAPILLI_TEST("壊れた設定: 部署は壊れたと分かる形で返し、チームも空に見せない") {
	Fixture f;
	LAPILLI_CHECK(f.call("POST", "/v1/departments", R"({"name":"a","slug":"a"})")->status == 201);
	LAPILLI_CHECK(f.call("POST", "/v1/teams", R"({"name":"a","slug":"a"})")->status == 201);
	f.store->write([](org::Tx& tx) { return tx.exec("UPDATE departments SET settings_json = '{'") + tx.exec("UPDATE teams SET settings_json = '{\"x\":1}'"); });
	const auto row = lapilli::json::parse(f.call("GET", "/v1/departments")->body).at("departments").at(0);
	LAPILLI_CHECK(row.at("settings").is_null() && row.at("effective_output").is_null() && row.at("settings_error").is_string());
	const auto team = lapilli::json::parse(f.call("GET", "/v1/teams")->body).at("teams").at(0);
	LAPILLI_CHECK(team.at("settings").is_null() && team.at("settings_error").is_string());
}

LAPILLI_TEST("登録簿が無ければ割り当ては 503") {
	Fixture f;
	f.code_writes.org = nullptr;
	f.code_reads.org = nullptr;
	LAPILLI_CHECK(f.error("PUT", "/v1/project-codes/Al/team", R"({"team_ids":[]})").second == "team_registry_unavailable");
	LAPILLI_CHECK(f.error("PUT", "/v1/project-codes/Al/subsidiary", R"({"subsidiary_ids":[]})").second == "subsidiary_registry_unavailable");
	LAPILLI_CHECK(lapilli::json::parse(f.call("GET", "/v1/project-codes/admin")->body).at("teams").empty());
}

LAPILLI_TEST("子会社の Discord: 本社の Bot で、その子会社のサーバーの物だけを読む") {
	Fixture f;
	const std::string guild = "123456789012345678";
	const auto create = [&](const std::string& name, const std::string& guild_json) {
		const auto made = f.call("POST", "/v1/subsidiaries", R"({"name":")" + name + R"(","guild_id":)" + guild_json + "}").value();
		return "/v1/subsidiaries/" + lapilli::json::parse(made.body).at("subsidiary").at("id").get<std::string>() + "/discord/channels";
	};
	const auto lab = create("lab", "\"" + guild + "\"");
	LAPILLI_CHECK(f.error("GET", lab) == Answer(503, "discord_read_unavailable"));
	std::vector<std::string> paths;
	int status = 200;
	const notify::DiscordRest rest({"https://d", "t"}, [&](const lapilli::http::ClientRequest& request) {
		LAPILLI_CHECK_EQ(request.method, std::string("GET"));
		paths.push_back(request.url.substr(9));
		lapilli::http::ClientResponse response;
		response.status = status;
		if (paths.back() == "/guilds/" + guild + "/channels") response.body = R"([{"id":"1","name":"a","type":0,"parent_id":"9"},{"id":"2","type":4}])";
		else if (paths.back() == "/channels/222222222222222222") response.body = R"({"id":"222222222222222222","guild_id":"999999999999999999"})";
		else if (paths.back() == "/channels/111111111111111111") response.body = R"({"id":"111111111111111111","guild_id":")" + guild + "\"}";
		else response.body = R"([{"id":"5","author":{"id":"u","username":"n","global_name":"N","bot":true},"timestamp":"t2","content":"new","attachments":[{}]},{"id":"4","author":{"id":"v","username":"m"},"timestamp":"t1"}])";
		return response;
	});
	f.deps.headquarters_rest = &rest;
	LAPILLI_CHECK(same(lapilli::json::parse(f.call("GET", lab)->body),
		lapilli::json::parse(R"({"channels":[{"id":"1","name":"a","type":0,"parent_id":"9"},{"id":"2","name":"","type":4,"parent_id":null}]})"), "channels"));
	LAPILLI_CHECK(same(lapilli::json::parse(f.call("GET", lab + "/111111111111111111/messages?limit=500&before=333333333333333333")->body),
		lapilli::json::parse(R"({"messages":[{"id":"4","author_id":"v","author_name":"m","bot":false,"ts":"t1","content":"","attachment_count":0},
			{"id":"5","author_id":"u","author_name":"N","bot":true,"ts":"t2","content":"new","attachment_count":1}]})"), "messages"));
	LAPILLI_CHECK_EQ(paths.back(), std::string("/channels/111111111111111111/messages?limit=100&before=333333333333333333"));
	LAPILLI_CHECK(f.error("GET", lab + "/222222222222222222/messages") == Answer(403, "channel_not_in_subsidiary_guild"));
	const auto asked = paths.size();
	LAPILLI_CHECK(f.error("GET", lab + "/1/messages") == Answer(400, "invalid_discord_id"));
	LAPILLI_CHECK(f.error("GET", lab + "/111111111111111111/messages?before=x") == Answer(400, "invalid_discord_id"));
	LAPILLI_CHECK(f.error("GET", create("none", "null")) == Answer(400, "guild_id_not_set"));
	LAPILLI_CHECK(f.error("GET", create("odd", "\"12\"")) == Answer(400, "invalid_guild_id"));
	LAPILLI_CHECK(f.error("GET", "/v1/subsidiaries/none/discord/channels") == Answer(404, "not_found"));
	LAPILLI_CHECK_EQ(paths.size(), asked);
	status = 500;
	LAPILLI_CHECK(f.error("GET", lab) == Answer(502, "discord_api_error"));
}

LAPILLI_TEST("チームの一覧: 1 つの設定が壊れていても、ほかのチームは返す。壊れた設定は空に見せない") {
	Fixture f;
	LAPILLI_CHECK(f.call("POST", "/v1/teams", R"({"name":"good","slug":"good"})")->status == 201);
	const auto made = lapilli::json::parse(f.call("POST", "/v1/teams", R"({"name":"bad","slug":"bad"})")->body);
	const auto id = made.at("team").at("id").get<std::string>();
	f.files.open().exec("UPDATE teams SET settings_json = '{broken' WHERE slug = 'bad'");
	const auto response = f.call("GET", "/v1/teams");
	LAPILLI_CHECK_EQ(response->status, 200);
	int broken = 0;
	int good = 0;
	const auto listed = lapilli::json::parse(response->body);
	for (const auto& team : listed.at("teams")) {
		if (team.at("id") == id) {
			++broken;
			LAPILLI_CHECK(team.at("settings").is_null() && team.contains("settings_error"));
		} else if (team.at("slug") == "good") {
			++good;
			LAPILLI_CHECK(team.at("settings").is_object() && !team.contains("settings_error"));
		}
	}
	LAPILLI_CHECK(broken == 1 && good == 1);
}
