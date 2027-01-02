// Domain: persistence
// DB 移行の運用 (C-11): 段階遷移の守り、毎晩の比較の時刻と重複防止、実行計画の形。
#include "db_migration/migration_ops.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::db_migration;

namespace {
//2027-01-02T00:00:00Z = 2027-01-02 09:00 JST
constexpr std::int64_t kJan2Utc = 1798848000000LL;
PlanConfig config() { return {.stores = {{"concordia", "/data/concordia.db"}, {"cloud_aws", "/data/runs.sqlite"}}, .database = "cc_copy_work"}; }
} // namespace

LAPILLI_TEST("二重書きは写し先が用意できてからだけ始まる") {
	LAPILLI_CHECK(!decide(Phase::idle, Event::start_dual_write, {}).allowed);
	const auto started = decide(Phase::idle, Event::start_dual_write, {.target_configured = true});
	LAPILLI_CHECK(started.allowed);
	LAPILLI_CHECK(started.next == Phase::dual_write);
	LAPILLI_CHECK(!decide(Phase::idle, Event::switch_reads, {.target_configured = true, .consecutive_verify_passes = 99}).allowed);
}

LAPILLI_TEST("読み替えは毎晩の比較が続けて通ってからだけ") {
	LAPILLI_CHECK(!decide(Phase::dual_write, Event::switch_reads, {.consecutive_verify_passes = 99}).allowed);
	const auto verifying = decide(Phase::dual_write, Event::nightly_verify_passed, {});
	LAPILLI_CHECK(verifying.next == Phase::verifying);
	LAPILLI_CHECK(!decide(Phase::verifying, Event::switch_reads, {.consecutive_verify_passes = kVerifyPassesToSwitch - 1}).allowed);
	const auto switched = decide(Phase::verifying, Event::switch_reads, {.consecutive_verify_passes = kVerifyPassesToSwitch});
	LAPILLI_CHECK(switched.allowed);
	LAPILLI_CHECK(switched.next == Phase::read_switched);
	//読み替え後の比較失敗で自動では戻らない
	LAPILLI_CHECK(decide(Phase::read_switched, Event::nightly_verify_failed, {}).next == Phase::read_switched);
}

LAPILLI_TEST("戻しはいつでも始められるが停止宣言が要り、確かめてから終わる") {
	for (const Phase phase : {Phase::dual_write, Phase::verifying, Phase::read_switched}) {
		LAPILLI_CHECK(!decide(phase, Event::start_rollback, {}).allowed);
		LAPILLI_CHECK(decide(phase, Event::start_rollback, {.service_stopped = true}).next == Phase::rolling_back);
	}
	LAPILLI_CHECK(!decide(Phase::idle, Event::start_rollback, {.service_stopped = true}).allowed);
	LAPILLI_CHECK(decide(Phase::rolling_back, Event::rollback_verified, {}).next == Phase::idle);
	LAPILLI_CHECK(!decide(Phase::rolling_back, Event::rollback_failed, {}).allowed);
}

LAPILLI_TEST("毎晩の比較は 03:00 JST で、同じ晩に 2 回走らせない") {
	const std::int64_t next = next_nightly_ms(kJan2Utc);	//09:00 JST → 翌 03:00 JST
	LAPILLI_CHECK_EQ(nightly_key(next), "2027-01-03");
	LAPILLI_CHECK_EQ(next, kJan2Utc + 18LL * 60 * 60 * 1000);
	//予定時刻ちょうどは次回
	LAPILLI_CHECK_EQ(next_nightly_ms(next), next + 24LL * 60 * 60 * 1000);
	//直近の予定 (2027-01-02 03:00 JST) を過ぎていて未実行なら走らせる
	LAPILLI_CHECK(nightly_due(kJan2Utc, std::nullopt));
	LAPILLI_CHECK(nightly_due(kJan2Utc, kJan2Utc - 24LL * 60 * 60 * 1000));
	//その晩に走っていれば走らせない
	LAPILLI_CHECK(!nightly_due(kJan2Utc, kJan2Utc - 6LL * 60 * 60 * 1000));
}

LAPILLI_TEST("実行計画は書く手を停止宣言なしに入れない") {
	const auto dry = plan_for(Phase::dual_write, config(), false);
	for (const auto& step : dry) LAPILLI_CHECK(!step.writes);
	LAPILLI_CHECK_EQ(dry.size(), 4u);	//保管庫ごとに scan + copy_dry_run
	const auto full = plan_for(Phase::dual_write, config(), true);
	LAPILLI_CHECK_EQ(full.size(), 8u);
	LAPILLI_CHECK_EQ(full.at(2).name, "copy");
	LAPILLI_CHECK(full.at(2).requires_service_stopped);
	//接続 URL は計画に入れない (道具が env から読む)
	for (const auto& step : full)
		for (const auto& arg : step.argv) LAPILLI_CHECK(arg.find("://") == std::string::npos);
	const auto nightly = nightly_verify_plan(config());
	LAPILLI_CHECK_EQ(nightly.size(), 2u);
	LAPILLI_CHECK_EQ(nightly.at(0).argv.at(0), "verify");
	const auto rollback = plan_for(Phase::rolling_back, config(), true);
	LAPILLI_CHECK_EQ(rollback.at(1).name, "reverse");
	LAPILLI_CHECK(plan_for(Phase::idle, config(), true).empty());
}
