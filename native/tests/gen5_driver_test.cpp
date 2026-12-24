// Domain: gen5-flow
// Gen5 の送り手 (TS 版 driver.test.ts と同じ場合)。変更列は一時ファイルの DB に置き、見張りと同じく seq で読んで渡す
#include "gen5/driver.hpp"
#include "gen5/driver_adapters.hpp"
#include "gen5/driver_runtime.hpp"
#include "gen5/job_store.hpp"

#include <lapilli/test/check.hpp>
#include <lapilli/crypto.hpp>

#include <filesystem>
#include <limits>

using namespace concordia::gen5;
using lapilli::sqlite::Database;
using lapilli::sqlite::Statement;

namespace {

#ifdef _WIN32
const std::string kCwd = "D:/MELPOT/ICEUnityProjects";
#else
const std::string kCwd = "/srv/ICEUnityProjects";
#endif

constexpr std::int64_t kForever = std::numeric_limits<std::int64_t>::max();

ProjectsConfig config() {
	return parse_projects_config(std::string(R"({"ICE":{"conflux_project":"ICE","praeforma_project":"p-ice",)"
		R"("replay":{"command":"node","args":["Tools/autoplay-run.mjs","--json"],"cwd":")" + kCwd + "\"}}}"));
}

std::vector<RegisteredProject> registered() {
	return {
		{"ICE", "ICE", kCwd, std::string("MELPOT/ICEUnityProjects")},
		{"Ai", "Amicii", std::nullopt, std::string("LUDIARS/Amicii")},
	};
}

lapilli::sqlite::OpenOptions create_options() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	options.busy_timeout_ms = 2000;
	return options;
}

std::filesystem::path temp_db() {
	return std::filesystem::temp_directory_path() / ("cc-gen5-" + lapilli::crypto::sha256_hex(lapilli::crypto::random_bytes(8)).substr(0, 12) + ".db");
}

struct Fixture {
	std::filesystem::path path = temp_db();
	concordia::management::EventLog log{Database::open(path.string(), create_options())};
	SqliteJobStore store{Database::open(path.string(), create_options())};
	Database raw = Database::open(path.string(), create_options());
	RegisteredGen5Projects projects{registered, config()};
	EventLogLedger ledger{log};
	std::atomic<std::int64_t> clock{1000};
	EventLogWriter writer{log, [this] { return ++clock; }};
	StageTracker tracker{ledger, writer};
	std::atomic<int> wakes{0};
	std::vector<std::string> warnings;
	Driver driver{DriverDeps{&projects, &tracker, &writer, &store, [this] { return clock.load(); }, [this] { ++wakes; },
		[this](const std::string& w) { warnings.push_back(w); }}};
	std::int64_t cursor = 0;
	int n = 0;

	~Fixture() {
		driver.stop();
		raw.close();
		std::error_code ignored;
		std::filesystem::remove(path, ignored);
		std::filesystem::remove(path.string() + "-wal", ignored);
		std::filesystem::remove(path.string() + "-shm", ignored);
	}

	//変更列の新しい記録を送り手へ (DriverRuntime の見張りと同じ)
	void feed() {
		for (const auto& event : log.after(cursor, 100)) {
			driver.on_event(to_observed_event(event));
			cursor = event.seq;
		}
	}
	void settle() {
		for (int i = 0; i < 5; ++i) {
			feed();
			driver.idle();
		}
	}
	void ingest(const std::string& source, const std::string& kind, const std::string& project = "ICE", const std::string& origin = "ai") {
		++n;
		const std::string key = source + ":" + kind + ":" + std::to_string(n);
		raw.prepare("INSERT INTO management_events (event_key, source, kind, project_code, origin, summary, observed_at, created_at) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, ?)")
			.bind_all(key, source, kind, project, origin, source + ":" + kind + " #" + std::to_string(n), ++clock, clock.load())
			.run();
		settle();
	}
	std::vector<std::string> cc(const std::string& kind) {
		auto stmt = raw.prepare("SELECT summary, origin FROM management_events WHERE source = 'cc' AND kind = ? ORDER BY seq");
		stmt.bind_all(kind);
		std::vector<std::string> out;
		stmt.for_each([&out](const Statement& s) { out.push_back(s.column_text(0)); });
		return out;
	}
	std::vector<Job> due(std::vector<JobKind> kinds) { return store.due(kinds, kForever, 10); }
};

ObservedEvent observed(const std::string& key, const std::string& source, const std::string& kind, const std::string& project,
	const std::string& summary = "s") {
	return ObservedEvent{key, source, kind, project, std::string("variant/1"), "system", summary, std::nullopt};
}

} // namespace

LAPILLI_TEST("段階の切り替わりを積み、8 の後の 1 で周回を +1 する (初回の 1 は周回 1)") {
	Fixture t;
	t.ingest("ig", "playtest-review", "ice");	//送信元の綴り ice → 登録 ICE
	t.ingest("ig", "feedback-stacked");
	t.ingest("cf", "rating", "ICE", "human");	//人が埋めた所も積むだけ (同じステップなので段階は動かない)
	t.driver.on_merge_return({"obs-1", "ICE", std::string(40, 'a'), "mtdev", "queued"});
	t.settle();
	t.ingest("ig", "playtest-review");
	LAPILLI_CHECK(t.cc("gen5-stage") == (std::vector<std::string>{"なし→1", "1→2", "2→8", "8→1"}));
	LAPILLI_CHECK(t.cc("gen5-cycle") == (std::vector<std::string>{"周回 1 を開始 (なし→1)", "周回 2 を開始 (8→1)"}));
	LAPILLI_CHECK(t.warnings.empty());
}

LAPILLI_TEST("同じ元の出来事を 2 度観測しても二重に積まない・数えない") {
	Fixture t;
	t.raw.prepare("INSERT INTO management_events (event_key, source, kind, project_code, origin, summary, observed_at, created_at) "
		"VALUES ('ig-1', 'ig', 'playtest-review', 'ICE', 'ai', 's', 1, 1)").run();
	t.settle();
	t.driver.on_event(observed("ig-1", "ig", "playtest-review", "ICE"));
	t.settle();
	LAPILLI_CHECK_EQ(t.cc("gen5-stage").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(t.cc("gen5-cycle").size(), std::size_t{1});
}

LAPILLI_TEST("Gen5 が無効なプロジェクトは何も積まない") {
	Fixture t;
	t.ingest("ig", "playtest-review", "Ai");
	t.ingest("di", "improvement_proposal", "Ai");
	LAPILLI_CHECK(t.cc("gen5-stage").empty());
	LAPILLI_CHECK(t.due({JobKind::Proposal}).empty());
}

LAPILLI_TEST("改善提案は cc:gen5-proposal を積んで振り分けジョブを作り、採用は Actio のジョブ、queued は再試遊のジョブ") {
	Fixture t;
	t.ingest("di", "improvement_proposal");
	t.ingest("cf", "adoption");
	t.driver.on_merge_return({"obs-1", "ICE", std::string(40, 'b'), "mtdev", "queued"});
	t.driver.on_merge_return({"obs-2", "ICE", std::string(40, 'b'), "mtdev", "duplicate"});
	t.settle();
	LAPILLI_CHECK_EQ(t.cc("gen5-proposal").size(), std::size_t{1});
	LAPILLI_CHECK(t.cc("gen5-proposal")[0].rfind("改善提案を受け付け、 振り分けに回しました: di:improvement_proposal #1", 0) == 0);
	const auto jobs = t.due({JobKind::Proposal, JobKind::Adoption, JobKind::Replay});
	std::vector<std::string> kinds;
	std::optional<std::string> replay_payload;
	std::string proposal_origin;
	for (const auto& job : jobs) {
		kinds.push_back(job_kind_name(job.kind));
		if (job.kind == JobKind::Replay) replay_payload = job.payload;
		if (job.kind == JobKind::Proposal) proposal_origin = job.origin_key;
	}
	std::sort(kinds.begin(), kinds.end());
	LAPILLI_CHECK(kinds == (std::vector<std::string>{"adoption", "proposal", "replay"}));
	LAPILLI_CHECK_EQ(*replay_payload, R"({"merge_commit_sha":")" + std::string(40, 'b') + R"(","branch":"mtdev"})");
	LAPILLI_CHECK_EQ(t.wakes.load(), 3);
	//同じ改善提案をもう一度観測してもジョブは増えない
	t.driver.on_event(observed(proposal_origin, "di", "improvement_proposal", "ICE"));
	t.settle();
	LAPILLI_CHECK_EQ(t.due({JobKind::Proposal}).size(), std::size_t{1});
}

LAPILLI_TEST("Revisor への提出は review-started (ステップ 7)、終局通知は review-verdict") {
	Fixture t;
	t.driver.on_review_submitted({"pr-1", 3, "MELPOT/ICEUnityProjects", "feat/x", std::string(40, 'c')});
	t.driver.on_revisor_notice(std::string("revisor"), "🔴 Revisor レビュー完了: MELPOT/ICEUnityProjects#3 はマージできません。", 100);
	t.driver.on_revisor_notice(std::string("discord:1"), "🔴 Revisor レビュー完了: MELPOT/ICEUnityProjects#3 はマージできません。", 101);
	t.settle();
	LAPILLI_CHECK(t.cc("gen5-review-started") == (std::vector<std::string>{"Revisor へローカル PR を提出しました: MELPOT/ICEUnityProjects#3 (feat/x)"}));
	LAPILLI_CHECK(t.cc("gen5-review-verdict") == (std::vector<std::string>{"MELPOT/ICEUnityProjects#3: マージ不可 (要対応)"}));
	LAPILLI_CHECK(t.cc("gen5-stage") == (std::vector<std::string>{"なし→7"}));
}

LAPILLI_TEST("Cc が作った Actio のタスク (cc:gen5-actio-task) から実装のジョブを作る (D28・CC-GEN5-DRIVE-09)") {
	Fixture t;
	const std::string summary = "Actio にタスクを作りました (t-1): x";
	t.driver.on_event(observed("cc:gen5-actio-task:a", "cc", "gen5-actio-task", "ICE", summary));
	t.driver.on_event(observed("cc:gen5-actio-task:a", "cc", "gen5-actio-task", "ICE", summary));
	t.driver.on_event(observed("cc:gen5-actio-task:b", "cc", "gen5-actio-task", "Ai", summary));
	t.driver.on_event(observed("at:task_created:1", "at", "task_created", "ICE", summary));
	t.settle();
	const auto jobs = t.due({JobKind::Implement});
	LAPILLI_CHECK(t.warnings.empty());
	LAPILLI_CHECK_EQ(jobs.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(jobs[0].project_code, std::string("ICE"));
	LAPILLI_CHECK_EQ(jobs[0].origin_key, std::string("cc:gen5-actio-task:a"));
	LAPILLI_CHECK_EQ(t.wakes.load(), 1);
}

LAPILLI_TEST("組み立て: 設定が空なら作らない。あれば起動後の記録だけを拾い、止まる") {
	const auto path = temp_db();
	{
		auto db = Database::open(path.string(), create_options());
		db.exec("CREATE TABLE project_codes (code TEXT PRIMARY KEY, project TEXT NOT NULL, repo_path TEXT, repo_origin TEXT)");
		db.exec("INSERT INTO project_codes VALUES ('ICE', 'ICE', NULL, 'MELPOT/ICEUnityProjects')");
	}
	DriverRuntimeOptions empty;
	empty.db_path = path.string();
	LAPILLI_CHECK(DriverRuntime::create(empty) == nullptr);

	std::vector<std::string> warnings;
	DriverRuntimeOptions options;
	options.db_path = path.string();
	options.open = create_options();
	options.config = config();
	options.now = [] { return std::int64_t{5000}; };
	options.warn = [&warnings](const std::string& w) { warnings.push_back(w); };
	{
		auto first = DriverRuntime::create(options);
		first->events().record_internal({"cc:gen5-note:old", "gen5-note", "ICE", std::nullopt, "system", "before start", std::nullopt}, 1);
	}
	auto runtime = DriverRuntime::create(options);
	runtime->start();
	auto raw = Database::open(path.string(), create_options());
	raw.exec("INSERT INTO management_events (event_key, source, kind, project_code, origin, summary, observed_at, created_at) "
		"VALUES ('ig:1', 'ig', 'playtest-review', 'ICE', 'ai', 's', 1, 1)");
	for (int i = 0; i < 3; ++i) {
		runtime->poll_once();
		runtime->driver().idle();
	}
	auto stages = raw.prepare("SELECT COUNT(*) FROM management_events WHERE source = 'cc' AND kind = 'gen5-stage'");
	LAPILLI_CHECK_EQ(stages.first([](const Statement& s) { return s.column_int64(0); }).value_or(-1), 1);
	runtime->stop();
	LAPILLI_CHECK(warnings.empty());
	raw.close();
	runtime.reset();
	std::error_code ignored;
	std::filesystem::remove(path, ignored);
	std::filesystem::remove(path.string() + "-wal", ignored);
	std::filesystem::remove(path.string() + "-shm", ignored);
}
