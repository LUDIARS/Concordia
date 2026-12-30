// Domain: project-code-registry
// P7a: project code の登録簿・/v1/project-codes・/projects と /project-code list
// 期待値は TS 版 (src/db/project-codes-repo.ts・api/project-codes.ts・api/project-code-origin.ts・project-code.ts・
// discord/commands/projects.ts・projects/resolver.ts) を native/parity/tools/project_codes.mjs で動かして書き出したもの
// (native/parity/fixtures/project_codes.json)。同じ行を入れた DB で C++ 版の答えが一字一句同じかを見る
#include "excubitor/client.hpp"
#include "excubitor/service_port.hpp"
#include "http/project_code_routes.hpp"
#include "notify/discord_commands.hpp"
#include "projects/registry.hpp"
#include "projects/resolver.hpp"
#include "projects/views.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <fstream>
#include <map>
#include <sstream>

using namespace concordia;
using namespace concordia::projects;
using lapilli::json::Json;
using lapilli::http::ServerRequest;
using lapilli::sqlite::Database;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/project_codes.json", std::ios::binary);
		std::stringstream buffer;
		buffer << in.rdbuf();
		auto parsed = lapilli::json::try_parse(buffer.str());
		if (!parsed) throw std::runtime_error("project_codes.json を読めない");
		return std::move(*parsed);
	}();
	return loaded;
}

const Json& scenario(const char* name) {
	for (const auto& s : fixture()["scenarios"]) {
		if (s["name"].get<std::string>() == name) return s;
	}
	throw std::runtime_error(std::string("scenario が無い: ") + name);
}

Database open_memory() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

//TS 版の移行が作った表 (CREATE TABLE の文そのもの) の DB
Database ts_shaped_db() {
	auto db = open_memory();
	db.exec(fixture()["schema"]["project_codes"]["sql"].get<std::string>());
	db.exec(fixture()["schema"]["project_code_renames"]["sql"].get<std::string>());
	return db;
}

std::optional<std::string> optional_string(const Json& value) {
	if (value.is_null()) return std::nullopt;
	return value.get<std::string>();
}

void insert_rows(Database& db, const Json& rows, bool with_public_issues = true) {
	for (const auto& row : rows) {
		std::vector<std::string> names;
		for (const auto& column : fixture()["columns"]) {
			const auto name = column.get<std::string>();
			if (!row.contains(name)) continue;
			if (name == "public_issues" && !with_public_issues) continue;
			names.push_back(name);
		}
		std::string sql = "INSERT INTO project_codes (";
		std::string marks;
		for (std::size_t i = 0; i < names.size(); ++i) {
			sql += (i ? ", " : "") + names[i];
			marks += i ? ", ?" : "?";
		}
		sql += ") VALUES (" + marks + ")";
		auto stmt = db.prepare(sql);
		for (std::size_t i = 0; i < names.size(); ++i) {
			const auto& value = row[names[i]];
			const int index = static_cast<int>(i) + 1;
			if (value.is_null()) stmt.bind_null(index);
			else if (value.is_string()) stmt.bind_text(index, value.get<std::string>());
			else stmt.bind_int64(index, value.get<std::int64_t>());
		}
		stmt.run();
	}
}

void insert_renames(Database& db, const Json& renames) {
	auto stmt = db.prepare("INSERT INTO project_code_renames (from_code, to_code, renamed_at) VALUES (?, ?, ?)");
	for (const auto& r : renames) {
		stmt.reset();
		stmt.bind_all(r["from_code"].get<std::string>(), r["to_code"].get<std::string>(), r["renamed_at"].get<std::int64_t>());
		stmt.run();
	}
}

ProjectCodesRepository repo_for(const Json& s, bool ts_schema = true) {
	auto db = ts_schema ? ts_shaped_db() : open_memory();
	ensure_project_codes_schema(db);
	if (!ts_schema) db.exec("ALTER TABLE project_codes DROP COLUMN public_issues");
	insert_rows(db, s["rows"], ts_schema);
	insert_renames(db, s["renames"]);
	return ProjectCodesRepository(std::move(db));
}

ServerRequest request(std::string method, const std::string& target) {
	ServerRequest r;
	r.method = std::move(method);
	r.target = target;
	const auto q = target.find('?');
	r.path = target.substr(0, q);
	if (q != std::string::npos) r.query = target.substr(q + 1);
	r.remote_address = "127.0.0.1";
	return r;
}

std::optional<lapilli::http::ServerResponse> get(const ProjectCodesRepository* repo, const std::string& path,
	const std::string& method = "GET") {
	http::ProjectCodeRouteDeps deps;
	deps.repo = repo;
	return http::handle_project_codes(deps, request(method, path), http::RequestContext{});
}

//TS 版の interaction 応答と同じ形 ({content?, embeds?, ephemeral})
std::string reply_text(const notify::InteractionReply& reply) {
	Json out = Json::object();
	if (!reply.content.empty() || reply.embeds.empty()) out["content"] = reply.content;
	if (!reply.embeds.empty()) out["embeds"] = reply.embeds;
	out["ephemeral"] = reply.ephemeral;
	return lapilli::json::stringify(out);
}

notify::InteractionContext command_context(const std::string& command, Json options = Json::array()) {
	notify::InteractionContext context;
	context.command = command;
	context.options = std::move(options);
	return context;
}

Json sub_command(const std::string& name) {
	Json option = Json::object();
	option["type"] = 1;
	option["name"] = name;
	return Json::array({option});
}

struct ColumnInfo {
	std::string name, type;
	std::int64_t notnull = 0, pk = 0;
	std::optional<std::string> dflt;
	bool operator==(const ColumnInfo&) const = default;
};

std::vector<ColumnInfo> table_info(Database& db, const std::string& table) {
	std::vector<ColumnInfo> out;
	auto stmt = db.prepare("SELECT name, type, \"notnull\", dflt_value, pk FROM pragma_table_info(?)");
	stmt.bind_all(table);
	stmt.for_each([&](const lapilli::sqlite::Statement& s) {
		out.push_back({s.column_text(0), s.column_text(1), s.column_int64(2), s.column_int64(4), s.column_optional<std::string>(3)});
	});
	return out;
}

std::vector<ColumnInfo> fixture_info(const std::string& table) {
	std::vector<ColumnInfo> out;
	for (const auto& c : fixture()["schema"][table]["columns"]) {
		out.push_back({c["name"].get<std::string>(), c["type"].get<std::string>(), c["notnull"].get<std::int64_t>(),
			c["pk"].get<std::int64_t>(), optional_string(c["dflt_value"])});
	}
	return out;
}

ProjectCodeRow resolver_row(const Json& r) {
	ProjectCodeRow row;
	row.code = r["code"].get<std::string>();
	row.project = r["project"].get<std::string>();
	row.repo_path = r["repo_path"].get<std::string>();
	return row;
}

} // namespace

LAPILLI_TEST("表: C++ 版が作る project_codes・project_code_renames は TS 版の移行と同じ列") {
	auto db = open_memory();
	ensure_project_codes_schema(db);
	LAPILLI_CHECK(table_info(db, "project_codes") == fixture_info("project_codes"));
	LAPILLI_CHECK(table_info(db, "project_code_renames") == fixture_info("project_code_renames"));
	//2 回目は何もしない
	ensure_project_codes_schema(db);
	//TS 版が作った表はそのまま通る
	auto ts = ts_shaped_db();
	ensure_project_codes_schema(ts);
	LAPILLI_CHECK(table_info(ts, "project_codes") == fixture_info("project_codes"));
}

LAPILLI_TEST("表: 列の足りない project_codes は使わずに止まる") {
	auto db = open_memory();
	db.exec("CREATE TABLE project_codes (code TEXT PRIMARY KEY, project TEXT NOT NULL, repo_path TEXT NOT NULL)");
	LAPILLI_CHECK_THROWS_AS(ensure_project_codes_schema(db), ProjectCodesSchemaError);
	auto renames = open_memory();
	renames.exec("CREATE TABLE project_code_renames (id INTEGER PRIMARY KEY, from_code TEXT NOT NULL)");
	LAPILLI_CHECK_THROWS_AS(ensure_project_codes_schema(renames), ProjectCodesSchemaError);
}

LAPILLI_TEST("HTTP: /v1/project-codes の一覧・admin・origin が TS 版と同じ (空・登録あり・多数)") {
	for (const char* name : {"empty", "populated", "bulk"}) {
		const auto& s = scenario(name);
		const auto repo = repo_for(s);
		for (const auto& c : s["http"]) {
			const auto path = c["path"].get<std::string>();
			const auto response = get(&repo, path);
			LAPILLI_CHECK(response.has_value());
			if (!response) continue;
			LAPILLI_CHECK_EQ(response->status, c["status"].get<int>());
			LAPILLI_CHECK_EQ(response->body, c["body"].get<std::string>());
		}
	}
}

LAPILLI_TEST("HTTP: public_issues の列が無い表 (移行 135 の前) でも同じ答え。public_issues は false と読む") {
	const auto& s = scenario("populated");
	const auto repo = repo_for(s, false);
	for (const auto& c : s["http"]) {
		const auto path = c["path"].get<std::string>();
		const auto response = get(&repo, path);
		LAPILLI_CHECK(response.has_value());
		if (!response) continue;
		LAPILLI_CHECK_EQ(response->status, c["status"].get<int>());
		if (path == "/v1/project-codes/admin") {
			auto expected = lapilli::json::parse(c["body"].get<std::string>());
			for (auto& entry : expected["entries"]) entry["public_issues"] = false;
			LAPILLI_CHECK_EQ(response->body, lapilli::json::stringify(expected));
		} else {
			LAPILLI_CHECK_EQ(response->body, c["body"].get<std::string>());
		}
	}
}

LAPILLI_TEST("HTTP: 書き込み・知らない口・登録簿なし・対象外の道") {
	const auto& s = scenario("populated");
	const auto repo = repo_for(s);
	const auto post = get(&repo, "/v1/project-codes", "POST");
	LAPILLI_CHECK(post.has_value());
	if (post) {
		LAPILLI_CHECK_EQ(post->status, 405);
		LAPILLI_CHECK_EQ(post->body, std::string("{\"error\":\"method_not_allowed\"}"));
	}
	const auto del = get(&repo, "/v1/project-codes/Cc", "DELETE");
	LAPILLI_CHECK(del.has_value() && del->status == 405);
	const auto head = get(&repo, "/v1/project-codes", "HEAD");
	LAPILLI_CHECK(head.has_value() && head->status == 200);
	const auto unknown = get(&repo, "/v1/project-codes/Cc");
	LAPILLI_CHECK(unknown.has_value() && unknown->status == 404);
	const auto deeper = get(&repo, "/v1/project-codes/Cc/origin/x");
	LAPILLI_CHECK(deeper.has_value() && deeper->status == 404);
	const auto none = get(nullptr, "/v1/project-codes");
	LAPILLI_CHECK(none.has_value());
	if (none) {
		LAPILLI_CHECK_EQ(none->status, 503);
		LAPILLI_CHECK_EQ(none->body, std::string("{\"error\":\"project_codes_unavailable\"}"));
	}
	LAPILLI_CHECK(!get(&repo, "/v1/project-codesx").has_value());
	LAPILLI_CHECK(!get(&repo, "/v1/staff").has_value());
}

LAPILLI_TEST("登録簿: 作業ディレクトリと origin からの引き当てが TS 版と同じ") {
	const auto& s = scenario("populated");
	const auto repo = repo_for(s);
	for (const auto& c : s["lookups"]["by_repo_path"]) {
		const auto found = repo.find_by_repo_path(c["input"].get<std::string>());
		const auto expected = optional_string(c["output"]);
		LAPILLI_CHECK_EQ(found ? std::optional<std::string>(found->code) : std::nullopt, expected);
	}
	for (const auto& c : s["lookups"]["by_repo_origin"]) {
		const auto found = repo.find_by_repo_origin(c["input"].get<std::string>());
		const auto expected = optional_string(c["output"]);
		LAPILLI_CHECK_EQ(found ? std::optional<std::string>(found->code) : std::nullopt, expected);
	}
	LAPILLI_CHECK(repo.find_by_code("Cc").has_value());
	LAPILLI_CHECK(!repo.find_by_code("cc").has_value());
	LAPILLI_CHECK_EQ(repo.renames().size(), std::size_t{8});
}

LAPILLI_TEST("Discord: /projects と /project-code list が TS 版と同じ文・埋め込み") {
	for (const char* name : {"empty", "populated", "bulk"}) {
		const auto& s = scenario(name);
		const auto repo = repo_for(s);
		const auto read = notify::project_rows_reader(&repo);
		const auto projects = notify::projects_command(read);
		const auto project_code = notify::project_code_command(read);
		LAPILLI_CHECK_EQ(reply_text(projects.run(command_context("projects"))),
			lapilli::json::stringify(s["discord"]["projects"]));
		LAPILLI_CHECK_EQ(reply_text(project_code.run(command_context("project-code", sub_command("list")))),
			lapilli::json::stringify(s["discord"]["project_code_list"]));
	}
}

LAPILLI_TEST("Discord: 登録していない副コマンドと読めないときの文") {
	const auto& s = scenario("populated");
	const auto repo = repo_for(s);
	const auto command = notify::project_code_command(notify::project_rows_reader(&repo));
	LAPILLI_CHECK_EQ(command.name, std::string("project-code"));
	LAPILLI_CHECK_EQ(command.options.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(command.options[0]["name"].get<std::string>(), std::string("list"));
	const auto add = command.run(command_context("project-code", sub_command("add")));
	LAPILLI_CHECK_EQ(add.content, std::string(notify::kInteractionUnknownCommand));
	LAPILLI_CHECK(add.ephemeral);
	const auto bare = command.run(command_context("project-code"));
	LAPILLI_CHECK_EQ(bare.content, std::string(notify::kInteractionUnknownCommand));

	const auto missing = notify::project_rows_reader(nullptr);
	const auto projects = notify::render_projects(missing);
	LAPILLI_CHECK_EQ(projects.content, std::string("project codes unavailable: project_codes_unavailable"));
	LAPILLI_CHECK(projects.embeds.empty());
	const auto list = notify::render_project_code_list(missing);
	LAPILLI_CHECK_EQ(list.content, std::string("⚠️ project code 一覧取得失敗: project_codes_unavailable"));
}

LAPILLI_TEST("純粋な関数: origin の owner/repo・通知の設定・切り詰め") {
	const auto& pure = fixture()["pure"];
	for (const auto& c : pure["owner_repo_from_origin"]) {
		LAPILLI_CHECK_EQ(owner_repo_from_origin(c["input"].get<std::string>()), optional_string(c["output"]));
	}
	for (const auto& c : pure["notification_preference"]) {
		LAPILLI_CHECK_EQ(lapilli::json::stringify(notification_preference_json(optional_string(c["input"]))),
			lapilli::json::stringify(c["output"]));
	}
	for (const auto& c : pure["clip"]) {
		LAPILLI_CHECK_EQ(clip_project_code_list(c["value"].get<std::string>(), c["max"].get<long long>()),
			c["output"].get<std::string>());
	}
}

LAPILLI_TEST("純粋な関数: 大文字小文字だけ違う code・改名の履歴") {
	const auto& pure = fixture()["pure"];
	for (const auto& c : pure["case_collision"]) {
		const auto warnings = case_collision_warnings(c["code"].get<std::string>(), c["registered"].get<std::vector<std::string>>());
		Json out = Json::array();
		for (const auto& w : warnings) {
			Json item = Json::object();
			item["kind"] = "case_collision";
			item["code"] = w.code;
			item["conflicts_with"] = w.conflicts_with;
			out.push_back(std::move(item));
		}
		LAPILLI_CHECK_EQ(lapilli::json::stringify(out), lapilli::json::stringify(c["output"]));
	}
	for (const auto& c : pure["renamed_from"]) {
		std::vector<ProjectCodeRename> renames;
		for (const auto& r : c["renames"]) {
			renames.push_back({r["from_code"].get<std::string>(), r["to_code"].get<std::string>(), r["renamed_at"].get<std::int64_t>()});
		}
		const auto got = renamed_from_by_code(renames, c["registered"].get<std::vector<std::string>>());
		std::map<std::string, std::vector<std::string>> expected;
		for (const auto& [key, value] : c["output"].items()) expected[key] = value.get<std::vector<std::string>>();
		LAPILLI_CHECK(got == expected);
	}
}

LAPILLI_TEST("純粋な関数: 作業ディレクトリ・文からの project の見当") {
	const auto& r = fixture()["pure"]["resolver"];
	std::vector<ProjectCodeRow> rows;
	for (const auto& row : r["rows"]) rows.push_back(resolver_row(row));
	const ProjectResolver resolver(rows);
	for (const auto& c : r["code_for_repo"]) {
		LAPILLI_CHECK_EQ(resolver.code_for_repo(c["input"].get<std::string>()), c["output"].get<std::string>());
	}
	for (const auto& c : r["codes_for_repos"]) {
		LAPILLI_CHECK(resolver.codes_for_repos(c["input"].get<std::vector<std::string>>()) == c["output"].get<std::vector<std::string>>());
	}
	for (const auto& c : r["target_from_text"]) {
		const auto got = resolver.target_from_text(c["title"].get<std::string>(), c["body"].get<std::string>());
		Json out;
		if (got) {
			out = Json::object();
			out["code"] = got->code;
			out["project"] = got->project;
			out["cwd"] = got->cwd;
		}
		LAPILLI_CHECK_EQ(lapilli::json::stringify(out), lapilli::json::stringify(c["output"]));
	}
}

LAPILLI_TEST("純粋な関数: Excubitor の答えからの port と、覚えた port への退避の候補") {
	const auto& pure = fixture()["pure"];
	for (const auto& c : pure["resolve_service_port"]) {
		const auto service = excubitor::parse_service(c["service"]);
		const auto expected = c["output"].is_null() ? std::nullopt : std::optional<int>(c["output"].get<int>());
		LAPILLI_CHECK_EQ(excubitor::resolve_service_port(service), expected);
	}
	for (const auto& c : pure["fallback_candidates"]) {
		const auto& input = c["input"];
		std::optional<excubitor::RememberedPort> remembered;
		if (!input["remembered"].is_null()) {
			remembered = excubitor::RememberedPort{input["remembered"]["port"].get<int>(), input["remembered"]["at"].get<std::int64_t>()};
		}
		const auto declared = input["declared"].is_null() ? std::nullopt : std::optional<int>(input["declared"].get<int>());
		const auto ttl = input.contains("ttlMs") ? input["ttlMs"].get<std::int64_t>() : excubitor::kRememberedPortTtlMs;
		const auto got = excubitor::fallback_candidates(remembered, declared, input["now"].get<std::int64_t>(), ttl);
		LAPILLI_CHECK(got == c["output"].get<std::vector<int>>());
	}
}
