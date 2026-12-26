// Domain: org-dictionary
// P9 の 7 段め、組織の辞書 (計画の決定 69): 共通ルール・運用ルール・スキルの口に同じ手順を流して、応答と表の形が
// TS 版 (native/parity/tools/dictionary.mjs) と同じかを見る。巡回のルールの扱い・守り・旗・リンクは C++ 版だけのテストで見る。
#include "dictionary/rules.hpp"
#include "http/dictionary_routes.hpp"
#include "http/not_ported_routes.hpp"
#include "org/registry.hpp"
#include "settings_support.hpp"
#include "support/test_paths.hpp"

#include <lapilli/test/check.hpp>

#include <lapilli/text.hpp>

#include <cstdio>

using namespace concordia;
using namespace concordia::test;

namespace {

std::filesystem::path path_of(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

void write_file(const std::filesystem::path& path, const std::string& content) {
	std::filesystem::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary) << content;
}

struct Fixture {
	Json data = load_fixture("dictionary.json");
	std::int64_t now = 0;
	int issued = 0;
	TempDb files;
	std::unique_ptr<org::Store> registry;
	std::unique_ptr<org::Store> store;
	std::filesystem::path place;
	std::unique_ptr<dictionary::SkillCatalog> catalog;
	http::DictionaryRouteDeps deps;
	web_sso::AdminActor actor = web_sso::AdminActor::Allowed;
	std::string remote = "127.0.0.1";

	Fixture() {
		auto org_db = files.open();
		org::ensure_schema(org_db);
		auto db = files.open();
		dictionary::ensure_rules_schema(db);
		dictionary::ensure_skills_schema(db);
		for (const auto& sql : data.at("seed")) db.exec(sql.get<std::string>());
		registry = std::make_unique<org::Store>(std::move(org_db));
		store = std::make_unique<org::Store>(std::move(db), dictionary::integer_columns());
		place = std::filesystem::canonical(files.dir);
		for (const auto& [name, content] : data.at("files").items()) write_file(place / path_of(name), content.get<std::string>());
		catalog = std::make_unique<dictionary::SkillCatalog>([this] { return dictionary::SkillRoots{(place / "root").string(), (place / "home").string()}; }, [this] { return now; });
		deps = {true, true, store.get(), registry.get(), catalog.get(), {[this] { return now; }, [this] {
			char text[37];
			std::snprintf(text, sizeof text, "00000000-0000-4000-8000-%012d", ++issued);
			return std::string(text);
		}}};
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
		if (auto answer = http::handle_dictionary(deps, request, context)) return answer;
		return http::handle_not_ported(request);
	}
	std::pair<int, std::string> error(const std::string& method, const std::string& target, const std::string& body = {}) {
		const auto response = call(method, target, body).value();
		return {response.status, lapilli::json::parse(response.body).value("error", std::string())};
	}

	//一時の場所を <root>・<home> に置き換える。区切りは / にそろえる
	void hide_paths(Json& value) const {
		if (value.is_structured()) {
			for (auto& item : value) hide_paths(item);
			if (value.is_object() && value.contains("rwf")) {
				auto text = std::filesystem::path(path_of(value.at("path").get<std::string>())).generic_u8string();
				std::string path(text.begin(), text.end());
				for (const char* root : {"root", "home"}) {
					const auto prefix = (place / root).generic_string();
					if (path.starts_with(prefix)) path = std::string("<") + root + ">" + path.substr(prefix.size());
				}
				value["path"] = path;
			}
		}
	}
};

//巡回のルールは C++ 版では動かないので、その 3 つの欄は比べない (下のテストで見る)
void drop_patrol_fields(Json& value) {
	if (!value.is_structured()) return;
	for (auto& item : value) drop_patrol_fields(item);
	if (value.is_object() && value.contains("readiness") && value.at("execution_mode") == Json("patrol")) {
		for (const char* key : {"action_config", "effective_config", "readiness"}) value.erase(key);
	}
}

std::string body_of(const Json& step) {
	if (!step.contains("body")) return {};
	auto body = step.at("body");
	if (body.is_object() && body.contains("content") && body.at("content").is_object()) {
		const auto part = body.at("content").at("repeat").get<std::string>();
		std::string content;
		for (int i = 0; i < body.at("content").at("times").get<int>(); ++i) content += part;
		body["content"] = content;
	}
	return lapilli::json::stringify(body);
}

} // namespace

LAPILLI_TEST("辞書の口の応答は TS 版と同じ") {
	Fixture f;
	for (const auto& step : f.data.at("steps")) {
		f.now = step.at("at").get<std::int64_t>();
		const auto target = step.at("target").get<std::string>();
		const auto response = f.call(step.at("method").get<std::string>(), target, body_of(step)).value();
		auto actual = lapilli::json::parse(response.body);
		auto expected = step.at("response");
		f.hide_paths(actual);
		drop_patrol_fields(actual);
		drop_patrol_fields(expected);
		const auto what = std::to_string(f.now) + " " + step.at("method").get<std::string>() + " " + target;
		LAPILLI_CHECK_EQ(response.status, step.at("status").get<int>());
		LAPILLI_CHECK(same(actual, expected, what));
	}
}

LAPILLI_TEST("スキルの解析と frontmatter の読み取りは TS 版と同じ") {
	const auto data = load_fixture("dictionary.json");
	std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/../../../src/skills/concordia.md", std::ios::binary);
	std::string official;
	if (in) {
		std::stringstream content;
		content << in.rdbuf();
		official = content.str();
	}
	std::optional<std::string> previous;
	bool first = true;
	for (const auto& entry : data.at("analyses")) {
		auto content = entry.at("text").get<std::string>();
		const bool uses_official = content == "official";
		if (uses_official) content = official;
		//公式の文が手元に無いか改行が違うとき (TS 版を消した後や CRLF の取り出し) は、それを使う 2 件を比べない
		const bool comparable = (!uses_official && !(previous && *previous == official)) || official.size() == data.at("official_bytes").get<std::size_t>();
		if (comparable) {
			const auto result = dictionary::analyze_skill(content, first ? std::nullopt : previous, "concordia");
			const Json actual{{"poison_score", result.poison_score}, {"poison_reasons", result.poison_reasons}, {"growth_score", result.growth_score}, {"growth_notes", result.growth_notes},
				{"size_bytes", result.size_bytes}, {"line_count", result.line_count}, {"section_count", result.section_count}, {"content_hash", result.content_hash}};
			LAPILLI_CHECK(same(actual, entry.at("result"), entry.at("text").get<std::string>()));
		}
		previous = content;
		first = false;
	}
	for (const auto& entry : data.at("documents")) {
		const auto parsed = dictionary::parse_skill_document(entry.at("text").get<std::string>(), "fallback");
		const Json actual{{"text", entry.at("text")}, {"name", parsed.name}, {"description", parsed.description}};
		LAPILLI_CHECK(same(actual, entry, "document"));
	}
}

LAPILLI_TEST("辞書の表の形は TS 版の移行の後と同じ") {
	Fixture f;
	auto db = f.files.open();
	for (const auto& [table, columns] : f.data.at("tables").items()) {
		auto statement = db.prepare("SELECT name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('" + table + "')");
		Json actual = Json::array();
		statement.for_each([&](const lapilli::sqlite::Statement& row) {
			actual.push_back(Json{{"name", row.column_text(0)}, {"type", row.column_text(1)}, {"notnull", row.column_int64(2)},
				{"dflt_value", row.column_is_null(3) ? Json(nullptr) : Json(row.column_text(3))}, {"pk", row.column_int64(4)}});
		});
		//列の並びは足した移行の順なので、名前で比べる
		const auto by_name = [](const Json& list) {
			Json out = Json::object();
			for (const auto& column : list) out[column.at("name").get<std::string>()] = column;
			return out;
		};
		LAPILLI_CHECK(same(by_name(actual), by_name(columns), table));
	}
}

LAPILLI_TEST("巡回のルールは見る・止める・消すだけで、動かす口は理由付きで断る") {
	Fixture f;
	const auto listed = lapilli::json::parse(f.call("GET", "/v1/rules?subsidiary_id=sub-1").value().body).at("rules").at(0);
	LAPILLI_CHECK(listed.at("action_config") == Json({{"kind", "material-chat"}, {"scope_key", "public"}}));
	LAPILLI_CHECK(listed.at("effective_config").is_null());
	LAPILLI_CHECK_EQ(listed.at("readiness").at("runnable").get<bool>(), false);
	LAPILLI_CHECK_EQ(f.error("POST", "/v1/rules/patrol-1/rollback", R"({"expected_revision":3,"to_revision":2})"), std::pair(503, std::string("patrol_unavailable")));
	for (const char* target : {"/v1/rules/sources", "/v1/rules/knowledge", "/v1/rules/runs", "/v1/rules/r1/learning", "/v1/skills/other"}) {
		LAPILLI_CHECK_EQ(f.error("GET", target), std::pair(404, std::string("not_ported")));
	}
	LAPILLI_CHECK_EQ(f.error("POST", "/v1/rules/assist", "{}"), std::pair(404, std::string("not_ported")));
	//新しいルールの名前は、配る先が読める形だけ
	for (const char* id : {"日報", "a b", "../x", "-x", ""}) {
		const auto body = lapilli::json::stringify(Json{{"id", id}, {"trigger_type", "tick"}, {"tick_sec", 60}, {"instructions", "知らせる"}});
		LAPILLI_CHECK_EQ(f.call("PUT", "/v1/rules", body).value().status, 400);
	}
	LAPILLI_CHECK_EQ(f.call("PUT", "/v1/rules", R"({"id":"Daily.report_2-a","trigger_type":"tick","tick_sec":60,"instructions":"知らせる"})").value().status, 200);
}

LAPILLI_TEST("辞書は組織モードだけで、書くには管理トークンと旗が要る") {
	Fixture f;
	const std::string body = R"({"kind":"allow","description":"x"})";
	f.deps.write_enabled = false;
	LAPILLI_CHECK_EQ(f.error("POST", "/v1/harness-rules", body), std::pair(503, std::string("org_write_disabled")));
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/harness-rules").value().status, 200);
	f.deps.write_enabled = true;
	f.actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/skills").value().status, 200);
	LAPILLI_CHECK(f.call("POST", "/v1/harness-rules", body).value().status >= 401);
	LAPILLI_CHECK(f.call("PUT", "/v1/rules", "{}").value().status >= 401);
	LAPILLI_CHECK(f.call("POST", "/v1/skills/snapshot", "{}").value().status >= 401);
	f.remote = "203.0.113.5";
	LAPILLI_CHECK(f.call("GET", "/v1/rules").value().status >= 401);
	f.deps.org_mode = false;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/rules").value().status, 404);
	f.deps.org_mode = true;
	f.remote = "127.0.0.1";
	f.deps.store = nullptr;
	LAPILLI_CHECK_EQ(f.error("GET", "/v1/rules"), std::pair(503, std::string("dictionary_unavailable")));
}

LAPILLI_TEST("ルールの記録は 7 日で消える") {
	Fixture f;
	constexpr std::int64_t kDay = 86400;
	dictionary::log_rule(*f.store, 100 * kDay, "old", "add", std::nullopt);
	dictionary::log_rule(*f.store, 107 * kDay, "kept", "add", std::nullopt);
	LAPILLI_CHECK_EQ(dictionary::rule_logs(*f.store, 10).size(), 2u);
	dictionary::log_rule(*f.store, 107 * kDay + 1, "new", "add", std::nullopt);
	const auto logs = dictionary::rule_logs(*f.store, 10);
	LAPILLI_CHECK_EQ(logs.size(), 2u);
	LAPILLI_CHECK(logs.at(1).at("rule_id") == Json("kept"));
}

LAPILLI_TEST("カタログは置き場の外を指すリンクを読まない") {
	Fixture f;
	write_file(f.place / "outside" / "SKILL.md", "---\nname: secret\n---\n");
	std::filesystem::create_directories(f.place / "root" / ".claude" / "skills" / "link");
	std::error_code error;
	std::filesystem::create_symlink(f.place / "outside" / "SKILL.md", f.place / "root" / ".claude" / "skills" / "link" / "SKILL.md", error);
	if (error) return;	//リンクを作れない環境 (権限の無い Windows)
	const auto listed = f.catalog->refresh();
	LAPILLI_CHECK(listed.dump().find("secret") == std::string::npos);
	LAPILLI_CHECK(listed.at("notes").dump().find("skill symlink escaped its root: skills/link") != std::string::npos);
}
