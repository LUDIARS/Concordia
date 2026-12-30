// Domain: checkout-lock
// P7e: チェックアウトの錠 (GET /v1/checkouts/lock) とサービスの版 (GET /v1/service-versions)。
// 期待値は TS 版 (src/checkouts/origin-identity.ts・lock-evaluator.ts・api/checkouts.ts・service-versions/service-selectors.ts・
// revisor-versions-client.ts・api/service-versions.ts) を native/parity/tools/revisor_write.mjs で動かして書き出したもの
// (native/parity/fixtures/revisor_write.json)。同じ入力で C++ 版の答えが同じかを見る (口の本文は一字一句)。
// service_test_claims の読み取り (表が無ければ 503 の材料) は C++ 版だけのテスト
#include "checkouts/lock.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <fstream>
#include <iostream>
#include <sstream>

using namespace concordia;
using namespace concordia::checkouts;
using lapilli::json::Json;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/revisor_write.json", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return lapilli::json::parse(text.str());
	}();
	return loaded;
}

bool same(const Json& actual, const Json& expected, const std::string& what = {}) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

std::optional<std::string> opt_text(const Json& value, const char* key) {
	if (!value.contains(key) || !value.at(key).is_string()) return std::nullopt;
	return value.at(key).get<std::string>();
}

LockSession session_of(const Json& value) {
	return LockSession{value.at("id"), value.at("status"), value.at("repo_path"), opt_text(value, "repo_origin"), opt_text(value, "target_project"),
		opt_text(value, "branch"), opt_text(value, "current_task"), value.at("started_at").get<std::int64_t>()};
}

TestClaim claim_of(const Json& value) {
	return TestClaim{value.at("id").get<std::int64_t>(), value.at("service"), value.at("session_id"), opt_text(value, "branch"), value.at("note"),
		value.at("started_at").get<std::int64_t>(), std::nullopt};
}

//TS の c.req.query (最初の値) と c.req.queries (全部)
std::optional<std::string> first_param(const std::string& query, const std::string& name) {
	const auto values = lapilli::url::query_get_all(lapilli::url::parse_query(query), name);
	if (values.empty()) return std::nullopt;
	return values.front();
}

ProjectLookup fixture_lookup() {
	static const std::vector<ProjectLookupRow> rows{{"Cc", "Concordia", "C:\\w\\Concordia\\", std::string("LUDIARS/Concordia")},
		{"Rv", "Revisor", "/w/Revisor", std::nullopt}};
	ProjectLookup lookup;
	lookup.list = [] { return rows; };
	lookup.find_by_code = [](const std::string& code) -> std::optional<ProjectLookupRow> {
		for (const auto& row : rows) if (row.code == code) return row;
		return std::nullopt;
	};
	lookup.find_by_repo_origin = [](const std::string& origin) -> std::optional<ProjectLookupRow> {
		for (const auto& row : rows) {
			if (row.repo_origin && lapilli::text::ascii_lower(*row.repo_origin) == lapilli::text::ascii_lower(origin)) return row;
		}
		return std::nullopt;
	};
	return lookup;
}

} // namespace

LAPILLI_TEST("repo origin checks and names match origin-identity.ts") {
	for (const auto& item : fixture().at("origin_checks")) {
		const auto input = item.at("input").is_string() ? std::optional<std::string>(item.at("input").get<std::string>()) : std::nullopt;
		const auto check = check_repo_origin(input);
		const Json actual = check.ok ? Json{{"ok", true}, {"origin", check.origin}} : Json{{"ok", false}, {"reason", check.reason}};
		LAPILLI_CHECK(same(actual, item.at("result"), item.at("input").dump()));
	}
	for (const auto& item : fixture().at("repo_names")) LAPILLI_CHECK_EQ(repo_name_of(item.at("origin")), item.at("result").get<std::string>());
	for (const auto& item : fixture().at("repo_dir_names")) LAPILLI_CHECK_EQ(repo_dir_name_of(item.at("path")), item.at("result").get<std::string>());
}

LAPILLI_TEST("checkout lock decisions match lock-evaluator.ts") {
	for (const auto& item : fixture().at("lock")) {
		std::vector<LockSession> sessions;
		for (const auto& s : item.at("sessions")) sessions.push_back(session_of(s));
		std::vector<TestClaim> claims;
		for (const auto& c : item.at("claims")) claims.push_back(claim_of(c));
		std::vector<std::string> roots;
		if (item.contains("roots")) roots = item.at("roots").get<std::vector<std::string>>();
		const CheckoutLockQuery query{"LUDIARS/Concordia", item.value("path", std::string("/w/Concordia")), "feat/x"};
		LAPILLI_CHECK(same(evaluate_checkout_lock(query, sessions, claims, roots), item.at("result"), item.at("name").get<std::string>()));
	}
}

LAPILLI_TEST("checkout lock route bodies and logs match api/checkouts.ts") {
	for (const auto& item : fixture().at("lock_route")) {
		const auto name = item.at("name").get<std::string>();
		std::vector<std::string> logs;
		CheckoutLockDeps deps;
		deps.claims = [&](std::int64_t now_sec) -> std::optional<std::vector<TestClaim>> {
			if (name == "claims_unwired") return std::nullopt;
			if (name == "claims_throw") throw std::runtime_error("db closed");
			logs.push_back("listActive " + std::to_string(now_sec));
			if (name == "held") {
				return std::vector<TestClaim>{TestClaim{3, "concordia", "c-1", std::nullopt, "テスト中", 200, std::nullopt}};
			}
			return std::vector<TestClaim>{};
		};
		deps.sessions = [] { return std::vector<LockSession>{}; };
		deps.workspace_roots = [] { return std::vector<std::string>{}; };
		deps.log = [&](const std::string& level, const std::string& message) { logs.push_back(level + " " + message); };
		deps.now_sec = [] { return std::int64_t{1797217200}; };
		const auto query = item.at("query").get<std::string>();
		const auto result = checkout_lock_route(deps, first_param(query, "repo_path"), first_param(query, "branch"), first_param(query, "repo_origin"));
		LAPILLI_CHECK_EQ(result.status, item.at("response").at("status").get<int>());
		LAPILLI_CHECK(same(result.body, item.at("response").at("body"), name));
		LAPILLI_CHECK(same(Json(logs), item.at("logs"), "logs " + name));
	}
}

LAPILLI_TEST("active claims are read only from service_test_claims, and a missing table is unavailable") {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", options);
	LAPILLI_CHECK(!list_active_claims(db, 1000000).has_value());
	db.exec(R"SQL(CREATE TABLE service_test_claims (id INTEGER PRIMARY KEY AUTOINCREMENT, service TEXT NOT NULL, session_id TEXT NOT NULL,
      branch TEXT, note TEXT NOT NULL DEFAULT '', started_at INTEGER NOT NULL, released_at INTEGER))SQL");
	db.exec("INSERT INTO service_test_claims (service, session_id, branch, note, started_at, released_at) VALUES "
			"('concordia', 's-1', NULL, 'live', 999000, NULL), ('concordia', 's-2', 'x', 'old', 100, NULL), ('revisor', 's-3', NULL, 'done', 999000, 999500)");
	const auto claims = list_active_claims(db, 1000000);
	LAPILLI_CHECK(claims.has_value());
	LAPILLI_CHECK_EQ(claims->size(), std::size_t{1});
	LAPILLI_CHECK_EQ(claims->at(0).session_id, std::string("s-1"));
}

LAPILLI_TEST("service selectors and the current project match service-selectors.ts") {
	const auto lookup = fixture_lookup();
	for (const auto& item : fixture().at("selectors")) {
		LAPILLI_CHECK(same(Json(expand_selectors(lookup, item.at("selectors").get<std::vector<std::string>>())), item.at("result"),
			item.at("selectors").dump()));
	}
	for (const auto& item : fixture().at("current_project")) {
		const auto& context = item.at("context");
		try {
			const auto project = resolve_current_project(lookup, context.at("repoPath"), opt_text(context, "repoOrigin"));
			LAPILLI_CHECK(item.contains("result"));
			if (item.contains("result")) LAPILLI_CHECK_EQ(project, item.at("result").get<std::string>());
		} catch (const UnknownProjectError& error) {
			LAPILLI_CHECK(item.contains("error"));
			if (item.contains("error")) LAPILLI_CHECK_EQ(std::string(error.what()), item.at("error").get<std::string>());
		}
	}
}

LAPILLI_TEST("service version answers are copied like RevisorServiceVersionsClient") {
	for (const auto& item : fixture().at("versions_client")) {
		std::vector<Json> urls;
		const pr::RevisorFetch fetch = [&](const lapilli::http::ClientRequest& request) {
			Json headers = Json::object();
			for (const auto& [name, value] : request.headers) {
				if (name == "x-concordia-actor") headers[name] = value;
			}
			urls.push_back(Json{{"url", request.url}, {"headers", headers}});
			lapilli::http::ClientResponse response;
			response.status = item.at("status").get<int>();
			response.body = item.at("body").is_string() ? item.at("body").get<std::string>() : item.at("body").dump();
			return response;
		};
		try {
			const auto versions = fetch_service_versions(fetch, "http://127.0.0.1:12930", {"Concordia", "a b&c"});
			LAPILLI_CHECK(item.contains("result"));
			if (item.contains("result")) LAPILLI_CHECK(same(versions, item.at("result"), "versions"));
		} catch (const std::exception& error) {
			LAPILLI_CHECK(item.contains("error"));
			if (item.contains("error")) LAPILLI_CHECK_EQ(std::string(error.what()), item.at("error").get<std::string>());
		}
		LAPILLI_CHECK(same(Json(urls), item.at("urls"), "urls"));
	}
}

LAPILLI_TEST("service versions route bodies match api/service-versions.ts") {
	for (const auto& item : fixture().at("versions_route")) {
		const auto name = item.at("name").get<std::string>();
		std::vector<std::string> logs;
		ServiceVersionsDeps deps;
		deps.projects = fixture_lookup();
		if (name != "unconfigured") {
			deps.versions = [&](const std::vector<std::string>& services) {
				if (name == "lookup_failed") throw std::runtime_error("Revisor service versions failed (502)");
				Json out = Json::array();
				for (const auto& s : services) out.push_back(Json{{"requested", s}, {"found", false}, {"services", Json::array()}});
				return out;
			};
		}
		deps.inspect_repo = [](const std::string& cwd) {
			if (cwd == "relative") throw std::runtime_error("implementation bind: repository/invalid_cwd");
			return cwd == "/x" ? RepoContext{"/x", std::string("LUDIARS/Concordia")} : RepoContext{cwd, std::nullopt};
		};
		deps.warn = [&](const std::string& message) { logs.push_back(message); };
		const auto query = lapilli::url::parse_query(item.at("query").get<std::string>());
		const auto services = lapilli::url::query_get_all(query, "service");
		const auto cwd = first_param(item.at("query").get<std::string>(), "cwd");
		const auto result = service_versions_route(deps, services, cwd);
		LAPILLI_CHECK_EQ(result.status, item.at("response").at("status").get<int>());
		LAPILLI_CHECK(same(result.body, item.at("response").at("body"), name));
		LAPILLI_CHECK(same(Json(logs), item.at("logs"), "logs " + name));
	}
}
