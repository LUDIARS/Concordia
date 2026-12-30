// Domain: ana-engine
// 運営の計測: 履歴だけから、別々の終わり方・待ち時間・理由ごとの数を出す。
#include "ana/surface/metrics.hpp"
#include "ana/surface/views.hpp"
#include "ana/surface_bench.hpp"

using namespace concordia::ana;
using namespace concordia::ana::test;
using concordia::ana::surface::Metrics;

namespace {

constexpr std::int64_t kStart = 1'800'000'000'000;

Json decision(const char* id, std::int64_t rev = 1) { return {{"decision", id}, {"rev", rev}}; }
Json kick(const char* id, const char* previous = "") { return {{"kick", id}, {"previous", previous}}; }

} // namespace

LAPILLI_TEST("results of every kind are counted apart") {
	Metrics m(kStart, kStart + 1000);
	std::int64_t at = kStart;
	for (const char* kind : {"result.succeeded", "result.succeeded", "result.failed", "result.cancelled", "result.timed_out", "result.rejected", "run.started", "run.completed", "run.failed",
			 "run.cancelled", "run.timed_out", "run.timed_out"}) {
		m.add({0, at++, "r", kind, kick("k")});
	}
	const auto out = m.result();
	LAPILLI_CHECK(out["results"] == Json({{"succeeded", 2}, {"failed", 1}, {"cancelled", 1}, {"timedOut", 1}}));
	LAPILLI_CHECK(out["runs"] == Json({{"started", 1}, {"completed", 1}, {"failed", 1}, {"cancelled", 1}, {"timedOut", 2}}));
	LAPILLI_CHECK(out["unmeasured"] == Json::array({"tokens", "cost"}));
	LAPILLI_CHECK(!out.contains("tokens") && !out.contains("cost"));
}

LAPILLI_TEST("waits count when they end inside the window") {
	Metrics m(kStart, kStart + 100000);
	m.add({0, kStart - 5000, "r", "decision.opened", decision("d1")});	//始まりは期間の前
	m.add({0, kStart - 4000, "r", "decision.opened", decision("d0")});
	m.add({0, kStart - 1000, "r", "decision.allowed", decision("d0")});	//終わりも前
	m.add({0, kStart + 1000, "r", "decision.allowed", decision("d1")});
	m.add({0, kStart + 2000, "r", "decision.opened", decision("d2")});
	m.add({0, kStart + 3000, "r", "decision.superseded", decision("d2")});
	m.add({0, kStart + 3000, "r", "decision.opened", decision("d2", 2)});
	m.add({0, kStart + 5000, "r", "decision.denied", decision("d2", 2)});
	m.add({0, kStart + 6000, "r", "decision.opened", decision("d3")});
	m.add({0, kStart + 9000, "r", "decision.expired", decision("d3")});	//答えていないので、待ち時間に入れない
	m.add({0, kStart + 100000, "r", "decision.expired", decision("d4")});	//期間の外
	const auto out = m.result();
	LAPILLI_CHECK(out["personWait"] == Json({{"count", 2}, {"medianMs", 2000}, {"p90Ms", 6000}, {"maxMs", 6000}}));
	LAPILLI_CHECK(out["decisions"] == Json({{"opened", 3}, {"allowed", 1}, {"denied", 1}, {"expired", 1}, {"kept", 0}, {"replaced", 1}}));
	LAPILLI_CHECK(out["processing"] == Json({{"count", 0}}));	//測れなかったものは 0 ミリ秒と書かない
}

LAPILLI_TEST("reissues, retries, queries and holds are separate") {
	Metrics m(kStart, kStart + 100000);
	m.add({0, kStart, "r", "kick.prepared", kick("k1")});
	m.add({0, kStart, "r", "kick.sent", kick("k1")});
	m.add({0, kStart, "r", "call", {{"operation", "Execute"}}});
	m.add({0, kStart + 10, "r", "call", {{"operation", "GetStatus"}}});
	m.add({0, kStart + 10, "r", "kick.not-accepted", kick("k1")});
	m.add({0, kStart + 11, "r", "kick.prepared", kick("k2", "k1")});	//出し直し
	m.add({0, kStart + 12, "r", "kick.sent", kick("k2")});
	m.add({0, kStart + 40, "r", "result.failed", kick("k2")});
	m.add({0, kStart + 41, "r", "step.retried", Json::object()});
	m.add({0, kStart + 42, "r", "kick.prepared", kick("k3", "k2")});	//業務の失敗の後の再試行
	m.add({0, kStart + 50, "r", "call", {{"operation", "GetResult"}}});
	m.add({0, kStart + 60, "r", "run.held", {{"reason", "reauth"}}});
	m.add({0, kStart + 61, "r", "run.held", {{"reason", "reauth"}}});
	m.add({0, kStart + 62, "r", "run.held", {{"reason", "conflict"}}});
	const auto out = m.result();
	LAPILLI_CHECK(out["requests"] == Json({{"sent", 2}, {"notAccepted", 1}, {"reissued", 1}, {"retried", 1}, {"queries", 2}}));
	LAPILLI_CHECK(out["held"] == Json({{"conflict", 1}, {"reauth", 2}}));
	LAPILLI_CHECK(out["processing"] == Json({{"count", 1}, {"medianMs", 28}, {"p90Ms", 28}, {"maxMs", 28}}));
}

LAPILLI_TEST("the window is cut from a long ledger") {
	SurfaceBench b;
	const auto old = b.clock;
	b.start("release-check");
	b.clock += 3600000;
	LAPILLI_CHECK(b.answer(DecisionChoice::deny) == AnswerOutcome::denied);
	b.clock = old + 100 * 86400000LL;	//判断の期限の最長より前の出来事は読まない
	b.start("release-check", "s2");
	b.clock += 7200000;
	LAPILLI_CHECK(b.answer(DecisionChoice::allow) == AnswerOutcome::allowed);
	const auto recent = surface::metrics_view(*b.runtime, 1);
	LAPILLI_CHECK_EQ(recent["runs"]["started"].get<int>(), 0);
	LAPILLI_CHECK_EQ(recent["runs"]["completed"].get<int>(), 1);
	LAPILLI_CHECK_EQ(recent["personWait"]["maxMs"].get<std::int64_t>(), std::int64_t{7200000});
	const auto all = surface::metrics_view(*b.runtime, 24 * 90);
	LAPILLI_CHECK_EQ(all["runs"]["cancelled"].get<int>(), 0);
	LAPILLI_CHECK_EQ(all["runs"]["completed"].get<int>(), 1);
}
