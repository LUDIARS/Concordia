// Domain: gen5-flow
// Gen5 の状態が読む DB と Excubitor の源 (TS 版 signal-source.test.ts と同じ場合を中心に)
#include "gen5/excubitor_services.hpp"
#include "gen5/sqlite_sources.hpp"

#include <lapilli/test/check.hpp>

#include <map>

using namespace concordia::gen5;
using lapilli::sqlite::Database;

namespace {

Database memory() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

//TS 版の表と同じ形 (schema.ts v71・management-sidecar、gen5-merge-return-migration)
void create_tables(Database& db) {
	db.exec(R"(
		CREATE TABLE project_codes (code TEXT PRIMARY KEY COLLATE BINARY, project TEXT NOT NULL COLLATE NOCASE UNIQUE,
			repo_path TEXT NOT NULL COLLATE NOCASE UNIQUE, repo_origin TEXT COLLATE NOCASE UNIQUE, added_by TEXT NOT NULL,
			created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL);
		CREATE TABLE management_events (seq INTEGER PRIMARY KEY AUTOINCREMENT, event_key TEXT NOT NULL UNIQUE, source TEXT NOT NULL,
			kind TEXT NOT NULL, project_code TEXT NOT NULL, target_key TEXT, origin TEXT NOT NULL CHECK(origin IN ('human', 'ai', 'system')),
			parent_request_id TEXT, summary TEXT NOT NULL, ref_url TEXT, observed_at INTEGER NOT NULL, created_at INTEGER NOT NULL);
		CREATE TABLE merge_playtest_returns (id INTEGER PRIMARY KEY, project_code TEXT NOT NULL, merge_commit_sha TEXT NOT NULL,
			branch TEXT NOT NULL, observation_key TEXT NOT NULL UNIQUE,
			status TEXT NOT NULL CHECK (status IN ('queued', 'disabled', 'duplicate', 'breaker_open', 'build_rejected')),
			reason TEXT, build_key TEXT, instruction_id TEXT, observed_at INTEGER NOT NULL);
	)");
}

void event(Database& db, const std::string& key, const std::string& source, const std::string& kind, const std::string& project,
	std::int64_t observed_at) {
	db.prepare("INSERT INTO management_events (event_key, source, kind, project_code, origin, summary, observed_at, created_at) "
		"VALUES (?, ?, ?, ?, 'ai', ?, ?, ?)")
		.bind_all(key, source, kind, project, source + ":" + kind, observed_at, observed_at + 1)
		.run();
}

void merge_return(Database& db, int id, const std::string& project, const std::string& status, std::int64_t at) {
	db.prepare("INSERT INTO merge_playtest_returns (id, project_code, merge_commit_sha, branch, observation_key, status, reason, observed_at) "
		"VALUES (?, ?, '0123456789abcdef0123', 'main', ?, ?, NULL, ?)")
		.bind_all(id, project, "obs-" + std::to_string(id), status, at)
		.run();
}

} // namespace

LAPILLI_TEST("表が無い DB は登録なし、変更列が無ければシグナルは読めない (throw)") {
	SqliteGen5Store store(memory());
	LAPILLI_CHECK(store.list().empty());
	LAPILLI_CHECK_THROWS(store.signals("ICE", {}));
}

LAPILLI_TEST("登録・別の綴りの変更列・(source, kind) ごとの最後・受付台帳を合わせる") {
	Database db = memory();
	create_tables(db);
	db.exec("INSERT INTO project_codes VALUES ('ICE', 'ICE', '/r/ice', NULL, 'me', 1, 1), ('Mn', 'Manus', '/r/mn', NULL, 'me', 1, 1), "
		"('MN', 'MakaiNui', '/r/mk', NULL, 'me', 1, 1)");
	event(db, "k1", "ig", "playtest-review", "ice", 100);
	event(db, "k2", "ig", "playtest-review", "ICE", 200);
	event(db, "k3", "cf", "build", "ICE", 150);
	event(db, "k4", "cf", "build", "mn", 999);	//曖昧な綴りは寄せない
	event(db, "k5", "cf", "build", "OTHER", 999);
	merge_return(db, 1, "ICE", "queued", 300);
	merge_return(db, 2, "ICE", "disabled", 400);
	SqliteGen5Store store(std::move(db));

	const auto registered = store.list();
	LAPILLI_CHECK_EQ(registered.size(), std::size_t(3));
	LAPILLI_CHECK_EQ(registered[0].code, std::string("ICE"));

	const auto signals = store.signals("ICE", registered);
	//seq 順: k2 (ig:playtest-review の最後), k3 (cf:build)、続いて受付台帳 observed / queued
	LAPILLI_CHECK_EQ(signals.size(), std::size_t(4));
	LAPILLI_CHECK_EQ(*signals[0].seq, std::int64_t(2));
	LAPILLI_CHECK_EQ(signals[0].observed_at, std::int64_t(200));
	LAPILLI_CHECK_EQ(signals[0].received_at, std::int64_t(201));
	LAPILLI_CHECK_EQ(*signals[1].seq, std::int64_t(3));
	LAPILLI_CHECK_EQ(signals[2].kind, std::string("observed"));
	LAPILLI_CHECK_EQ(signals[2].summary, std::string("disabled 0123456789ab (main)"));
	LAPILLI_CHECK_EQ(signals[3].kind, std::string("queued"));
	LAPILLI_CHECK_EQ(signals[3].observed_at, std::int64_t(300));
	LAPILLI_CHECK_EQ(*judge_steps(steps(), signals, 500).current_step, 8);

	LAPILLI_CHECK(store.latest_events_by_source_kind({}).empty());
	LAPILLI_CHECK(!store.latest_merge_return("Mn", false));
}

LAPILLI_TEST("Excubitor の一覧: services が無ければ空、形が違えば throw、state は文字列にする") {
	const auto list = parse_excubitor_services(R"({"services":[{"code":"ingenium","name":"Ingenium","state":"running","port":1},{"code":"x","state":3}]})");
	LAPILLI_CHECK_EQ(list.size(), std::size_t(2));
	LAPILLI_CHECK_EQ(*list[0].name, std::string("Ingenium"));
	LAPILLI_CHECK_EQ(list[0].state, std::string("running"));
	LAPILLI_CHECK(!list[1].name);
	LAPILLI_CHECK_EQ(list[1].state, std::string("3"));
	LAPILLI_CHECK(parse_excubitor_services("{}").empty());
	LAPILLI_CHECK(parse_excubitor_services(R"({"services":null})").empty());
	LAPILLI_CHECK_THROWS(parse_excubitor_services("[]"));
	LAPILLI_CHECK_THROWS(parse_excubitor_services("not json"));
	LAPILLI_CHECK_THROWS(parse_excubitor_services(R"({"services":[{"name":"no code"}]})"));
}

LAPILLI_TEST("Excubitor の口: URL と待つ上限、届かなければ throw") {
	std::string seen_url;
	std::int64_t seen_timeout = 0;
	bool reachable = true;
	HttpGet http{[&](const std::string& url, std::int64_t timeout) -> std::optional<std::string> {
		seen_url = url;
		seen_timeout = timeout;
		if (!reachable) return std::nullopt;
		return std::string(R"({"services":[{"code":"actio","name":"Actio","state":"stopped"}]})");
	}};
	const ExcubitorServices source("http://127.0.0.1:17332//", 5000, http);
	LAPILLI_CHECK_EQ(source.services()[0].code, std::string("actio"));
	LAPILLI_CHECK_EQ(seen_url, std::string("http://127.0.0.1:17332/api/v1/services"));
	LAPILLI_CHECK_EQ(seen_timeout, std::int64_t(5000));
	reachable = false;
	LAPILLI_CHECK_THROWS(source.services());
}

LAPILLI_TEST("Excubitor の場所: CONCORDIA_EXCUBITOR_URL → EXCUBITOR_URL → 既定") {
	std::map<std::string, std::string> vars;
	auto env = [&vars](const char* name) -> std::optional<std::string> {
		const auto found = vars.find(name);
		return found == vars.end() ? std::nullopt : std::optional<std::string>(found->second);
	};
	LAPILLI_CHECK_EQ(excubitor_base_url(env), std::string("http://127.0.0.1:17332"));
	vars["EXCUBITOR_URL"] = " http://e:1/ ";
	LAPILLI_CHECK_EQ(excubitor_base_url(env), std::string("http://e:1"));
	vars["CONCORDIA_EXCUBITOR_URL"] = "  ";
	LAPILLI_CHECK_EQ(excubitor_base_url(env), std::string("http://e:1"));
	vars["CONCORDIA_EXCUBITOR_URL"] = "http://c:2";
	LAPILLI_CHECK_EQ(excubitor_base_url(env), std::string("http://c:2"));
}

LAPILLI_TEST("Actio の読み取りは C++ 版にまだ無いので actio_unavailable と答える") {
	const UnavailableActio actio;
	try {
		actio.open_tasks("ICE", "ICE");
		LAPILLI_CHECK(false);
	} catch (const SourceFailure& failure) {
		LAPILLI_CHECK(failure.code() == SourceErrorCode::ActioUnavailable);
	}
}
