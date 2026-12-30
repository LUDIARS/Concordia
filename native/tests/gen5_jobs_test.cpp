// Domain: gen5-flow
// 送り手の永続ジョブの表と走らせ手 (TS 版 job-store.test.ts と同じ場合と、C++ 版の列の糸)
#include "gen5/job_runner.hpp"
#include "gen5/job_store.hpp"

#include <lapilli/test/check.hpp>

#include <limits>
#include <thread>

using namespace concordia::gen5;
using lapilli::sqlite::Database;
using namespace std::chrono_literals;

namespace {

Database memory() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

const EnabledProject kProject{.code = "ICE", .name = "ICE", .repo_path = std::nullopt, .config = ProjectConfig{.conflux_project = "ICE", .praeforma_project = "p", .ux_sources = {}, .actio_assignee = std::nullopt, .replay = std::nullopt}};

class FakeProjects final : public ProjectDirectory {
public:
	bool enabled = true;
	std::optional<EnabledProject> by_code(const std::string& code) const override {
		if (enabled && code == "ICE") return kProject;
		return std::nullopt;
	}
	std::optional<EnabledProject> by_repository(const std::string&) const override { return std::nullopt; }
};

NewJob job(const std::string& key, JobKind kind = JobKind::Proposal, std::optional<std::string> payload = std::nullopt) {
	return NewJob{key, kind, "ICE", "e1", std::move(payload)};
}

constexpr std::int64_t kForever = std::numeric_limits<std::int64_t>::max();

} // namespace

LAPILLI_TEST("同じキーは 1 度だけ積み、取り出しは 1 か所だけが取れる") {
	SqliteJobStore store(memory());
	LAPILLI_CHECK(store.enqueue(job("proposal:a"), 10));
	LAPILLI_CHECK(!store.enqueue(job("proposal:a"), 11));
	LAPILLI_CHECK(store.due({JobKind::Proposal}, 9, 10).empty());
	const auto due = store.due({JobKind::Proposal}, 10, 10);
	LAPILLI_CHECK_EQ(due.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(due[0].key, std::string("proposal:a"));
	LAPILLI_CHECK(store.due({JobKind::Replay}, 10, 10).empty());
	LAPILLI_CHECK(store.claim("proposal:a", 12));
	LAPILLI_CHECK(!store.claim("proposal:a", 12));
}

LAPILLI_TEST("再起動: running で残ったジョブは pending に戻し attempts を足す") {
	SqliteJobStore store(memory());
	store.enqueue(job("replay:a", JobKind::Replay, std::string("{}")), 1);
	store.claim("replay:a", 2);
	LAPILLI_CHECK_EQ(store.recover_running(3), 1);
	const auto found = *store.find("replay:a");
	LAPILLI_CHECK(found.state == JobState::Pending);
	LAPILLI_CHECK_EQ(found.attempts, 1);
	LAPILLI_CHECK_EQ(*found.payload, std::string("{}"));
}

LAPILLI_TEST("migration 185 のままの表 (implement を入れられない) では起動しない") {
	auto db = memory();
	db.exec("CREATE TABLE gen5_jobs (key TEXT PRIMARY KEY, kind TEXT NOT NULL CHECK (kind IN ('proposal', 'adoption', 'replay')), "
		"project_code TEXT NOT NULL, origin_key TEXT NOT NULL, state TEXT NOT NULL, attempts INTEGER NOT NULL DEFAULT 0, "
		"next_attempt_at INTEGER NOT NULL, payload TEXT, last_error TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL)");
	LAPILLI_CHECK_THROWS(SqliteJobStore(std::move(db)));
}

LAPILLI_TEST("結果どおりに表を進める (retry は回数と次の時刻、done は payload を残す)") {
	SqliteJobStore store(memory());
	FakeProjects projects;
	std::int64_t now = 100;
	std::vector<JobOutcome> outcomes = {JobOutcome::retry("busy", 50, true, PayloadPatch{true, std::string(R"({"p":1})")}), JobOutcome::done()};
	int calls = 0;
	JobHandler handler = [&](const Job&, const EnabledProject&, const std::atomic<bool>&) { return outcomes.at(calls++); };
	JobRunner runner(JobRunnerDeps{&store, &projects, {{JobKind::Proposal, handler}}, [&] { return now; }, [](const std::string&) {}, 1000ms});
	store.enqueue(job("proposal:a"), now);
	runner.run_one(*store.find("proposal:a"));
	auto found = *store.find("proposal:a");
	LAPILLI_CHECK(found.state == JobState::Pending);
	LAPILLI_CHECK_EQ(found.attempts, 1);
	LAPILLI_CHECK_EQ(found.next_attempt_at, 150);
	LAPILLI_CHECK_EQ(*found.payload, std::string(R"({"p":1})"));
	LAPILLI_CHECK_EQ(*found.last_error, std::string("busy"));
	now = 150;
	runner.run_one(*store.find("proposal:a"));
	found = *store.find("proposal:a");
	LAPILLI_CHECK(found.state == JobState::Done);
	LAPILLI_CHECK_EQ(*found.payload, std::string(R"({"p":1})"));
	LAPILLI_CHECK(!found.last_error.has_value());
}

LAPILLI_TEST("Gen5 から外したプロジェクトのジョブは走らせずに失敗で閉じる") {
	SqliteJobStore store(memory());
	FakeProjects projects;
	projects.enabled = false;
	int calls = 0;
	JobHandler handler = [&](const Job&, const EnabledProject&, const std::atomic<bool>&) { ++calls; return JobOutcome::done(); };
	JobRunner runner(JobRunnerDeps{&store, &projects, {{JobKind::Proposal, handler}}, [] { return std::int64_t{1}; }, [](const std::string&) {}, 1000ms});
	store.enqueue(job("proposal:a"), 1);
	runner.run_one(*store.find("proposal:a"));
	LAPILLI_CHECK_EQ(calls, 0);
	LAPILLI_CHECK(store.find("proposal:a")->state == JobState::Failed);
}

LAPILLI_TEST("投げた手は回数を数えて 5 分後にやり直す") {
	SqliteJobStore store(memory());
	FakeProjects projects;
	std::vector<std::string> warnings;
	JobHandler handler = [](const Job&, const EnabledProject&, const std::atomic<bool>&) -> JobOutcome { throw std::runtime_error("boom"); };
	JobRunner runner(JobRunnerDeps{&store, &projects, {{JobKind::Adoption, handler}}, [] { return std::int64_t{10}; },
		[&](const std::string& w) { warnings.push_back(w); }, 1000ms});
	store.enqueue(job("adoption:a", JobKind::Adoption), 1);
	runner.run_one(*store.find("adoption:a"));
	const auto found = *store.find("adoption:a");
	LAPILLI_CHECK(found.state == JobState::Pending);
	LAPILLI_CHECK_EQ(found.attempts, 1);
	LAPILLI_CHECK_EQ(found.next_attempt_at, 10 + 5 * 60'000);
	LAPILLI_CHECK_EQ(*found.last_error, std::string("unexpected_error"));
	LAPILLI_CHECK_EQ(warnings.size(), std::size_t{1});
}

LAPILLI_TEST("手の無い種類は取り出さず pending のまま残す (P4 で配分の手を足すまで)") {
	SqliteJobStore store(memory());
	FakeProjects projects;
	int calls = 0;
	JobHandler handler = [&](const Job&, const EnabledProject&, const std::atomic<bool>&) { ++calls; return JobOutcome::done(); };
	JobRunner runner(JobRunnerDeps{&store, &projects, {{JobKind::Replay, handler}}, [] { return std::int64_t{10}; }, [](const std::string&) {}, 1000ms});
	LAPILLI_CHECK_EQ(runner.lane_kinds().size(), std::size_t{1});
	store.enqueue(job("proposal:a"), 1);
	store.enqueue(job("replay:a", JobKind::Replay), 1);
	runner.drain_all_once();
	LAPILLI_CHECK_EQ(calls, 1);
	LAPILLI_CHECK(store.find("proposal:a")->state == JobState::Pending);
	LAPILLI_CHECK(store.find("replay:a")->state == JobState::Done);
	JobRunner empty(JobRunnerDeps{&store, &projects, {}, [] { return std::int64_t{10}; }, [](const std::string&) {}, 1000ms});
	LAPILLI_CHECK(empty.lane_kinds().empty());
}

LAPILLI_TEST("起こすと列の糸が期限の来たジョブを回し、止めると終わる") {
	SqliteJobStore store(memory());
	FakeProjects projects;
	std::atomic<int> calls{0};
	JobHandler handler = [&](const Job&, const EnabledProject&, const std::atomic<bool>&) { ++calls; return JobOutcome::done(); };
	JobRunner runner(JobRunnerDeps{&store, &projects, {{JobKind::Proposal, handler}}, [] { return std::int64_t{10}; }, [](const std::string&) {}, 60s});
	store.enqueue(job("proposal:a"), 1);
	store.claim("proposal:a", 1);	//前のプロセスが走らせたまま止まった
	runner.start();
	for (int i = 0; i < 200 && calls.load() == 0; ++i) std::this_thread::sleep_for(5ms);
	LAPILLI_CHECK_EQ(calls.load(), 1);
	store.enqueue(job("proposal:b"), 1);
	runner.tick();
	for (int i = 0; i < 200 && calls.load() < 2; ++i) std::this_thread::sleep_for(5ms);
	LAPILLI_CHECK_EQ(calls.load(), 2);
	runner.stop();
	LAPILLI_CHECK(store.find("proposal:b")->state == JobState::Done);
	LAPILLI_CHECK_EQ(transport_retry_delay(1), 60'000);
	LAPILLI_CHECK_EQ(transport_retry_delay(3), 240'000);
	LAPILLI_CHECK_EQ(transport_retry_delay(20), 3'600'000);
	(void)kForever;
}
