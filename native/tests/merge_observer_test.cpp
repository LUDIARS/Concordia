// Domain: conflux-integration
// P7e: Conflux の設定・マージ後の再試遊の受付 (MergeReturnService と createMergeObserver)・Conflux へのフック・表の DDL。
// 期待値は TS 版 (src/conflux/config.ts・policy.ts・merge-return-policy.ts・merge-return-service.ts・merge-return-repository.ts・
// merge-observer.ts・移行 152・153) を native/parity/tools/revisor_write.mjs で動かして書き出したもの
// (native/parity/fixtures/revisor_write.json)。同じ入力で C++ 版の答えが同じかを見る。
// ingenium だけを受ける設定・遮断器の読み取り・フックの配送と送り直しは C++ 版だけのテスト
#include "conflux/merge_return.hpp"
#include "shared/iso_time.hpp"
#include "shared/repo_origin.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <unistd.h>
#endif

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace concordia;
using namespace concordia::conflux;
using lapilli::json::Json;
using lapilli::sqlite::Database;
using lapilli::sqlite::Statement;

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

lapilli::sqlite::OpenOptions create_options() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return options;
}

//使い捨ての DB ファイル (記録の確かめにもう 1 本つなぐ)
struct TempDb {
	std::filesystem::path path;
	explicit TempDb(const std::string& name)
		: path(std::filesystem::temp_directory_path() / ("concordia-p7e-" + name + "-" + std::to_string(::getpid()) + ".db")) {
		remove();
	}
	~TempDb() { remove(); }
	void remove() const {
		for (const char* suffix : {"", "-wal", "-shm", "-journal"}) std::filesystem::remove(path.string() + suffix);
	}
	Database open() const { return Database::open(path.string(), create_options()); }
};

Json query_rows(Database& db, const std::string& sql) {
	Json rows = Json::array();
	auto statement = db.prepare(sql);
	statement.for_each([&rows](const Statement& s) {
		Json row = Json::object();
		for (int i = 0; i < s.column_count(); ++i) {
			const auto name = s.column_name(i);
			if (s.column_is_null(i)) row[name] = nullptr;
			else if (name == "observed_at" || name == "enabled_at") row[name] = s.column_int64(i);
			else row[name] = s.column_text(i);
		}
		rows.push_back(std::move(row));
	});
	return rows;
}

pr::LocalPr merged_pr(const Json& value) {
	pr::LocalPr p;
	p.id = value.at("id").get<std::string>();
	p.number = value.at("number").get<double>();
	p.repository = value.at("repository").get<std::string>();
	p.status = value.at("status").get<std::string>();
	p.check_status = value.at("checkStatus").get<std::string>();
	p.head_ref = value.at("headRef").get<std::string>();
	p.base_ref = value.at("baseRef").get<std::string>();
	p.head_sha = value.at("headSha").get<std::string>();
	if (value.at("mergeCommitSha").is_string()) p.merge_commit_sha = value.at("mergeCommitSha").get<std::string>();
	p.created_at = value.at("createdAt").get<std::string>();
	p.updated_at = value.at("updatedAt").get<std::string>();
	return p;
}

std::function<std::optional<std::string>(const char*)> env_of(const Json& env) {
	return [env](const char* key) -> std::optional<std::string> {
		if (!env.contains(key)) return std::nullopt;
		return env.at(key).get<std::string>();
	};
}

constexpr std::int64_t kNow = 1797217200000;	//2026-12-14T03:00:00.000Z (TS の Date.now の差し替えと同じ)

} // namespace

// ---- 表の DDL ----

LAPILLI_TEST("conflux schema: same tables, columns and indexes as TS migrations 152 and 153") {
	auto db = Database::open(":memory:", create_options());
	ensure_conflux_schema(db);
	ensure_conflux_schema(db);	//2 回目は確かめるだけ
	const auto& want = fixture().at("schema");
	for (const char* table : {"conflux_hook_outbox", "merge_playtest_returns", "merge_playtest_return_projects"}) {
		const auto sql = query_rows(db, std::string("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = '") + table + "'");
		LAPILLI_CHECK(same(sql.at(0).at("sql"), want.at(table).at("sql"), std::string(table) + " sql"));
		const auto indexes = query_rows(db, std::string("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = '") + table +
			"' AND sql IS NOT NULL ORDER BY name");
		LAPILLI_CHECK(same(indexes, want.at(table).at("indexes"), std::string(table) + " indexes"));
		std::vector<std::string> columns;
		for (const auto& column : want.at(table).at("columns")) columns.push_back(column.at("name").get<std::string>());
		LAPILLI_CHECK(db.table_columns(table) == columns);
	}
	auto old = Database::open(":memory:", create_options());
	old.exec("CREATE TABLE merge_playtest_returns (id INTEGER PRIMARY KEY, project_code TEXT)");
	LAPILLI_CHECK_THROWS_AS(ensure_conflux_schema(old), ConfluxSchemaError);
}

// ---- 設定 ----

LAPILLI_TEST("conflux config reads like readConfluxConfig, except that only the ingenium agent is accepted") {
	for (const auto& item : fixture().at("conflux_config")) {
		const auto& env = item.at("env");
		const auto what = env.dump();
		const bool other_agent = item.contains("result") && [&] {
			for (const auto& [code, settings] : item.at("result").at("mergeReturns").items()) {
				if (settings.at("agent") != "ingenium") return true;
			}
			return false;
		}();
		try {
			const auto config = read_conflux_config(env_of(env));
			LAPILLI_CHECK(item.contains("result"));
			LAPILLI_CHECK(!other_agent);
			Json integrations = Json::array();
			for (const auto& b : config.integrations) {
				integrations.push_back(Json{{"prId", b.pr_id}, {"projectCode", b.project_code}, {"repository", b.repository}, {"decisionId", b.decision_id},
					{"commit", b.commit}});
			}
			Json returns = Json::object();
			for (const auto& [code, s] : config.merge_returns) returns[code] = Json{{"platforms", s.platforms}, {"agent", s.agent}, {"build", s.build}};
			const Json hook = config.hook ? Json{{"base", config.hook->base}, {"token", config.hook->token}} : Json(nullptr);
			LAPILLI_CHECK(same(Json{{"integrations", integrations}, {"mergeReturns", returns}, {"hook", hook}}, item.at("result"), what));
		} catch (const ConfluxConfigError& error) {
			if (other_agent) {
				//C++ 版は Muse などへの指令を写していないので、ingenium 以外の agent は起動を止める (決定 41)
				LAPILLI_CHECK(std::string(error.what()).find("is not supported by the C++ edition") != std::string::npos);
			} else {
				LAPILLI_CHECK(item.contains("error"));
				if (item.contains("error")) LAPILLI_CHECK_EQ(std::string(error.what()), item.at("error").get<std::string>());
			}
		}
	}
}

// ---- 判断 ----

LAPILLI_TEST("merge return policy, keys, observation keys, integration events and retry delays match TS") {
	const auto& policy = fixture().at("merge_return_policy");
	for (const auto& item : policy.at("decide")) {
		LAPILLI_CHECK_EQ(decide_merge_return(item.at("duplicate").get<bool>(), item.at("enabled").get<bool>(), item.at("breaker_open").get<bool>()),
			item.at("result").get<std::string>());
	}
	for (const auto& item : policy.at("keys")) {
		const auto& t = item.at("target");
		LAPILLI_CHECK_EQ(merge_return_key({t.at("project_code"), t.at("merge_commit_sha"), t.at("branch")}), item.at("key").get<std::string>());
	}
	for (const auto& item : policy.at("is_merge_commit")) {
		const auto sha = item.at("sha").is_string() ? std::optional<std::string>(item.at("sha").get<std::string>()) : std::nullopt;
		LAPILLI_CHECK_EQ(is_merge_commit(sha), item.at("result").get<bool>());
	}
	for (const auto& item : policy.at("observation_keys")) {
		LAPILLI_CHECK_EQ(merge_observation_key(item.at("code"), item.at("id"), item.at("sha")), item.at("result").get<std::string>());
	}
	const IntegrationBinding binding{"lp-1", "Cc", "LUDIARS/Concordia", "d1", "abcdef1"};
	for (const auto& item : policy.at("integration")) {
		const auto& p = item.at("pr");
		const auto event = integration_event(binding, {p.at("id"), p.at("status"), p.at("repository"), p.at("headSha")});
		LAPILLI_CHECK(same(event ? *event : Json(nullptr), item.at("result"), p.dump()));
	}
	for (const auto& item : policy.at("retry")) LAPILLI_CHECK_EQ(hook_retry_ms(item.at("attempts").get<std::int64_t>()), item.at("result").get<std::int64_t>());
}

// ---- マージ後の再試遊の受付 ----

LAPILLI_TEST("merge observer records the same returns and reports as createMergeObserver") {
	const auto& want = fixture().at("merge_returns");
	TempDb file("merge-returns");
	auto db = file.open();
	ensure_conflux_schema(db);
	db.exec(R"SQL(CREATE TABLE autonomous_loop_breaker (id INTEGER PRIMARY KEY CHECK (id = 1), opened_at INTEGER, reason TEXT,
      cooldown_ms INTEGER NOT NULL DEFAULT 1800000))SQL");
	db.exec("INSERT INTO autonomous_loop_breaker (id) VALUES (1)");
	MergeReturnStore store(file.open());
	const auto enabled_at = store.sync_enabled_projects({"Cc", "Bd"}, kNow - 3600000);
	Json enabled = Json::object();
	for (const auto& [code, at] : enabled_at) enabled[code] = at;
	LAPILLI_CHECK(same(enabled, want.at("enabled_at"), "enabled_at"));

	const std::map<std::string, MergeReturnSettings> settings{{"Cc", {{"windows"}, "ingenium", false}}, {"Bd", {{"windows"}, "ingenium", true}}};
	const std::vector<ObserverProject> projects{{"Cc", "LUDIARS/Concordia"}, {"Bd", "https://github.com/LUDIARS/Board.git"}, {"Off", "LUDIARS/Off"}};
	std::vector<std::string> reports;
	std::vector<MergeReturnRecord> recorded;
	std::vector<pr::LocalPr> summaries;
	std::map<std::string, Json> details;
	MergeObserverDeps deps;
	deps.enabled_at = enabled_at;
	deps.store = &store;
	deps.settings = [&](const std::string& code) -> std::optional<MergeReturnSettings> {
		const auto it = settings.find(code);
		if (it == settings.end()) return std::nullopt;
		return it->second;
	};
	deps.list_projects = [&] { return projects; };
	deps.find_project_by_repo_origin = [&](const std::string& origin) -> std::optional<ObserverProject> {
		for (const auto& project : projects) {
			if (lapilli::text::ascii_lower(shared::normalize_repo_origin(*project.repo_origin)) == lapilli::text::ascii_lower(origin)) return project;
		}
		return std::nullopt;
	};
	deps.pull_request = [&](const std::string& id) -> std::optional<pr::LocalPr> {
		const auto it = details.find(id);
		if (it == details.end()) return std::nullopt;
		if (it->second.is_string()) throw std::runtime_error("detail failed");
		return merged_pr(it->second);
	};
	deps.list_merges = [&](std::int64_t since) {
		reports.push_back("listMerges since " + std::to_string(since));
		return summaries;
	};
	deps.report = [&](const std::string& message) { reports.push_back(message); };
	deps.now = [] { return kNow; };
	deps.on_recorded = [&](const MergeReturnRecord& record) { recorded.push_back(record); };
	MergeObserver observer(std::move(deps));
	LAPILLI_CHECK(observer.can_discover());

	for (const auto& step : want.at("steps")) {
		const auto label = step.at("label").get<std::string>();
		if (label == "breaker_open") db.exec("UPDATE autonomous_loop_breaker SET opened_at = " + std::to_string(kNow - 1000) + ", reason = 'consecutive_failures'");
		LAPILLI_CHECK_EQ(observer.observe(merged_pr(step.at("pr"))), step.at("result").get<bool>());
		if (label == "duplicate_while_open") db.exec("UPDATE autonomous_loop_breaker SET opened_at = NULL, reason = NULL");
	}
	//巡回 (TS 版と同じ要約と詳細)
	const auto sha = [](char c) { return std::string(40, c); };
	const auto summary = [&](const std::string& id, const std::string& repository, const std::string& merge_sha, std::int64_t updated) {
		return merged_pr(Json{{"id", id}, {"number", 1}, {"repository", repository}, {"status", "merged"}, {"checkStatus", "passed"}, {"headRef", ""},
			{"baseRef", "main"}, {"headSha", ""}, {"mergeCommitSha", merge_sha}, {"createdAt", ""}, {"updatedAt", shared::format_iso_ms(updated)}});
	};
	summaries = {summary("lp-20", "ludiars/concordia", sha('b'), kNow - 500), summary("lp-21", "LUDIARS/Concordia", sha('c'), kNow - 400),
		summary("lp-22", "LUDIARS/Concordia", sha('d'), kNow - 300), summary("lp-23", "LUDIARS/Concordia", sha('e'), kNow - 200),
		summary("lp-1", "LUDIARS/Concordia", sha('1'), kNow - 1000), summary("lp-24", "LUDIARS/Concordia", "short", kNow - 100),
		summary("lp-25", "LUDIARS/Off", sha('f'), kNow - 100), summary("lp-26", "LUDIARS/Concordia", sha('2'), kNow - 7200000)};
	auto detail20 = summary("lp-20", "LUDIARS/Concordia", sha('b'), kNow - 500);
	details["lp-20"] = Json{{"id", "lp-20"}, {"number", 1}, {"repository", "LUDIARS/Concordia"}, {"status", "merged"}, {"checkStatus", "passed"},
		{"headRef", ""}, {"baseRef", "main"}, {"headSha", ""}, {"mergeCommitSha", sha('b')}, {"createdAt", ""}, {"updatedAt", detail20.updated_at}};
	details["lp-21"] = Json{{"id", "lp-21"}, {"number", 1}, {"repository", "LUDIARS/Concordia"}, {"status", "merged"}, {"checkStatus", "passed"},
		{"headRef", ""}, {"baseRef", "main"}, {"headSha", ""}, {"mergeCommitSha", sha('0')}, {"createdAt", ""},
		{"updatedAt", shared::format_iso_ms(kNow - 400)}};
	details["lp-22"] = Json("throw");
	std::atomic<bool> stopping{false};
	observer.discover(stopping);

	LAPILLI_CHECK(same(Json(reports), want.at("reports"), "reports"));
	Json recorded_json = Json::array();
	for (const auto& r : recorded) {
		recorded_json.push_back(Json{{"project_code", r.project_code}, {"merge_commit_sha", r.merge_commit_sha}, {"branch", r.branch},
			{"observation_key", r.observation_key}, {"observed_at", r.observed_at}, {"build_key", nullptr}, {"instruction_id", nullptr}, {"status", r.status},
			{"reason", r.reason ? Json(*r.reason) : Json(nullptr)}});
	}
	LAPILLI_CHECK(same(recorded_json, want.at("recorded"), "recorded"));
	LAPILLI_CHECK(same(query_rows(db,
						   "SELECT project_code, merge_commit_sha, branch, observation_key, status, reason, build_key, instruction_id, observed_at "
						   "FROM merge_playtest_returns ORDER BY id"),
		want.at("rows"), "rows"));
	LAPILLI_CHECK(same(query_rows(db, "SELECT project_code, enabled_at FROM merge_playtest_return_projects ORDER BY project_code"), want.at("projects"),
		"projects"));
	LAPILLI_CHECK_EQ(store.recent().size(), want.at("rows").size());
}

LAPILLI_TEST("breaker is read only and closes once the cooldown has passed") {
	auto db = Database::open(":memory:", create_options());
	LAPILLI_CHECK(!read_breaker(db, kNow).open);	//表が無ければ CLOSED
	db.exec("CREATE TABLE autonomous_loop_breaker (id INTEGER PRIMARY KEY, opened_at INTEGER, reason TEXT, cooldown_ms INTEGER NOT NULL DEFAULT 1800000)");
	LAPILLI_CHECK(!read_breaker(db, kNow).open);	//行が無ければ CLOSED
	db.exec("INSERT INTO autonomous_loop_breaker (id, opened_at, reason, cooldown_ms) VALUES (1, " + std::to_string(kNow - 1000) + ", 'oscillation', 60000)");
	const auto open = read_breaker(db, kNow);
	LAPILLI_CHECK(open.open);
	LAPILLI_CHECK(open.reason == std::optional<std::string>("oscillation"));
	LAPILLI_CHECK(!read_breaker(db, kNow + 60000).open);
}

LAPILLI_TEST("config refuses agents other than ingenium and unknown keys") {
	const auto read = [](const std::string& value) {
		return read_conflux_config([value](const char* key) -> std::optional<std::string> {
			if (std::string(key) == "CONCORDIA_MERGE_PLAYTEST_RETURN") return value;
			return std::nullopt;
		});
	};
	LAPILLI_CHECK_THROWS_AS(read(R"({"Cc":{"platforms":["windows"]}})"), ConfluxConfigError);	//既定は muse
	LAPILLI_CHECK_THROWS_AS(read(R"({"Cc":{"platforms":["windows"],"agent":"dots"}})"), ConfluxConfigError);
	LAPILLI_CHECK_THROWS_AS(read(R"({"Cc":{"platforms":["windows"],"agent":"ingenium","x":1}})"), ConfluxConfigError);
	const auto ok = read(R"({"Cc":{"platforms":["windows"],"agent":"ingenium","build":false}})");
	LAPILLI_CHECK(ok.any());
	LAPILLI_CHECK(!ok.merge_returns.at("Cc").build);
	//TS 版 main (fe73e5501) の値: Amicii も ingenium に切り替わったので C++ 版でもそのまま読める (旧値の Ai は muse で、C++ 版は起動しなかった)
	const auto main_value = read(R"({"Amicii":{"platforms":["windows"],"agent":"ingenium","build":false},"ICE":{"platforms":["windows"],"agent":"ingenium","build":false}})");
	LAPILLI_CHECK_EQ(main_value.merge_returns.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(main_value.merge_returns.at("Amicii").agent, std::string("ingenium"));
	LAPILLI_CHECK_THROWS_AS(read(R"({"Ai":{"platforms":["mac"],"agent":"muse","build":false}})"), ConfluxConfigError);
	LAPILLI_CHECK(!read_conflux_config([](const char*) -> std::optional<std::string> { return std::nullopt; }).any());
}

LAPILLI_TEST("conflux worker sends the integration hook once and retries failed deliveries") {
	auto db = Database::open(":memory:", create_options());
	ensure_conflux_schema(db);
	MergeReturnStore store(std::move(db));
	std::int64_t now = kNow;
	std::vector<lapilli::http::ClientRequest> sent;
	int status = 503;
	ConfluxWorkerDeps deps;
	deps.store = &store;
	deps.integrations = {IntegrationBinding{"lp-1", "Cc", "LUDIARS/Concordia", "d1", "abcdef1"}};
	deps.pull_request = [](const std::string& id) -> std::optional<pr::LocalPr> {
		pr::LocalPr p;
		p.id = id;
		p.repository = "ludiars/concordia";
		p.status = "merged";
		p.head_sha = "abcdef1234";
		return p;
	};
	deps.hook = ConfluxHook{"http://127.0.0.1:12931", "secret-token"};
	std::vector<std::string> warnings;
	deps.warn = [&](const std::string& message) { warnings.push_back(message); };
	deps.fetch = [&](const lapilli::http::ClientRequest& request) {
		sent.push_back(request);
		lapilli::http::ClientResponse response;
		response.status = status;
		return response;
	};
	deps.now = [&] { return now; };
	ConfluxWorker worker(std::move(deps));
	worker.tick();
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(sent[0].url, std::string("http://127.0.0.1:12931/api/hooks/integration"));
	LAPILLI_CHECK(lapilli::http::header_value(sent[0].headers, "authorization") == std::optional<std::string>("Bearer secret-token"));
	LAPILLI_CHECK(same(lapilli::json::parse(sent[0].body),
		Json{{"source", "revisor"}, {"outcome", "integrated"}, {"projectCode", "Cc"}, {"decisionId", "d1"}, {"commit", "abcdef1"}, {"ref", "lp-1"}}));
	LAPILLI_CHECK(warnings == (std::vector<std::string>{"Conflux hook delivery failed; event retained"}));
	now += 2000;
	worker.tick();	//送り直しは 60 秒後
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{1});
	now += 60000;
	status = 204;
	worker.tick();
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{2});
	now += 120000;
	worker.tick();	//届いたものは送らず、同じ統合のフックも積み直さない
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{2});
	LAPILLI_CHECK(store.has_hook("integration:lp-1:d1"));
	LAPILLI_CHECK(store.pending_hooks(now + 10'000'000).empty());
}
