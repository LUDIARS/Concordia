// Domain: ana-engine
// 受入 (QA): 台帳の停止点の総当たり。Cc がどの取引で止まっても、効果は 1 つで終わる
#include "ana/acceptance/rig.hpp"

#include <sstream>

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using R = RunStatus;
using Wire = Site::Wire;

//--- 停止点の総当たり

namespace {

struct Plan {
	std::string name;
	std::function<void(Rig&)> prepare;
	//提供者と人の側で毎回起きること。Cc が止まって途中で抜けても、次の回で同じ所から続けられる形にする
	std::function<void(Rig&, const std::string& run, int round)> act;
	std::set<R> ends{R::completed};
};

struct Played {
	std::string id;
	std::int64_t transactions = 0;
	int stops = 0;
};

Played play(Rig& rig, const Plan& plan, bool keep_people) {
	Played out;
	if (plan.prepare) plan.prepare(rig);
	for (int round = 0; round < 80; ++round) {
		try {
			if (out.id.empty()) out.id = rig.start(rig.request()).id;
			rig.tend(out.id);
			if (plan.act) plan.act(rig, out.id, round);
		} catch (const Crash&) {
			++out.stops;
			for (;;) {
				try {
					rig.boot(keep_people);
					break;
				} catch (const Crash&) {
					++out.stops;
				}
			}
		}
		rig.audit();
		if (!out.id.empty() && is_terminal(rig.run(out.id).status)) break;
		rig.clock += 2500;
	}
	out.transactions = rig.store.count;
	return out;
}

//受け付けた依頼を 1 回りごとに進め、知らせを新しい順に届ける。受領が返るまで同じ知らせを出し直す
void work_and_tell(Rig& rig, std::set<std::string>& told, bool stop_when_asked) {
	for (auto& [kick, row] : rig.kiln().rows) {
		if (row.result) continue;
		if (stop_when_asked && !row.cancel_id.empty()) rig.kiln().finish(kick, rig.kiln().stopped(kick));
		else if (row.now().status == ExecStatus::accepted) rig.kiln().progress(kick);
		else if (!stop_when_asked) rig.kiln().finish(kick, rig.placed(row.request));
	}
	for (const auto& [kick, row] : rig.kiln().rows) {
		for (auto seq = static_cast<std::int64_t>(row.trail.size()); seq >= 1; --seq) {
			const auto event = rig.kiln().event(kick, seq);
			if (told.contains(event.event_id)) continue;
			const auto reply = rig.engine->report_event("kiln", event);
			if (!reply) throw lapilli::test::Failure("知らせを受け取らない: " + event.event_id);
			told.insert(event.event_id);
		}
	}
}

std::vector<Plan> plans() {
	std::vector<Plan> out;
	out.push_back({"plain", {}, {}});
	out.push_back({"reply lost", [](Rig& g) { g.kiln().wires = {Wire::reply_lost}; }, {}});
	out.push_back({"request lost", [](Rig& g) { g.kiln().wires = {Wire::request_lost}; }, {}});
	out.push_back({"request late", [](Rig& g) { g.kiln().wires = {Wire::late, Wire::late}; }, [](Rig& g, const auto&, int round) {
		if (round == 3 || round == 20) g.kiln().deliver_late();
	}});
	out.push_back({"client throws", [](Rig& g) { g.kiln().wires = {Wire::broken}; g.atlas().wires = {Wire::broken}; }, {}});
	out.push_back({"read reply lost", [](Rig& g) { g.atlas().wires = {Wire::reply_lost, Wire::request_lost}; }, {}});
	out.push_back({"refused as expired", [](Rig& g) { g.kiln().refusals = {ErrorCode::expired}; }, {}});
	out.push_back({"retry", [](Rig& g) {
		g.kiln().behave = [&g](const ExecuteRequest& r) { return std::optional(r.target.attempt == 1 ? g.kiln().bad(r, "shelf-busy", true) : g.placed(r)); };
	}, {}});
	const auto told = std::make_shared<std::set<std::string>>();
	out.push_back({"job with notices", [told](Rig& g) { told->clear(); g.kiln().behave = nullptr; }, [told](Rig& g, const auto&, int) { work_and_tell(g, *told, false); }});
	out.push_back({"stop while running", [told](Rig& g) { told->clear(); g.kiln().behave = nullptr; }, [told](Rig& g, const std::string& id, int round) {
		if (round >= 3 && !g.run(id).cancel) (void)g.engine->cancel(id, kNagi, "stop");
		work_and_tell(g, *told, true);
	}, {R::cancelled}});
	out.push_back({"stop before sending", {}, [](Rig& g, const std::string& id, int) {
		if (!is_terminal(g.run(id).status) && !g.run(id).cancel) (void)g.engine->cancel(id, kNagi, "stop");
	}, {R::cancelled, R::completed}});
	return out;
}

void sweep(const Plan& plan, const std::string& how, const std::function<void(FaultyStore&)>& arm, bool keep_people, int least_stops = 1) {
	Rig rig;
	arm(rig.store);
	std::ostringstream why;
	why << plan.name << " / " << how << ": ";
	try {
		const auto played = play(rig, plan, keep_people);
		const auto run = rig.run(played.id);
		if (played.stops < least_stops) throw lapilli::test::Failure("止まらなかった");
		const bool one_effect = rig.kiln().committed() == 1;
		const bool ended = plan.ends.contains(run.status) && (run.status == R::cancelled || one_effect);
		const bool waits = (run.status == R::waiting_person || run.status == R::blocked) && !run.reason.empty() && rig.kiln().committed() <= 1;
		if (!ended && !waits) throw lapilli::test::Failure(std::string(name_of(run.status)) + " " + run.reason + ", effects " + std::to_string(rig.kiln().committed()));
		//つながっていて人も応じる筋書きなので、待ちのまま終わるのも見落としとして扱う
		if (!ended) throw lapilli::test::Failure("待ちのまま: " + std::string(name_of(run.status)) + " " + run.reason + " " + run.message);
	} catch (const std::exception& error) {
		throw lapilli::test::Failure(why.str() + error.what());
	}
}

}

LAPILLI_TEST("Cc stopped at every ledger transaction recovers to one effect") {
	std::int64_t tried = 0;
	for (const auto& plan : plans()) {
		std::int64_t first = 0;	//起動の取引の次から
		std::int64_t total = 0;
		{
			Rig rig;
			first = rig.store.count + 1;
			total = play(rig, plan, true).transactions;
		}
		LAPILLI_CHECK(total > first);
		for (std::int64_t n = first; n <= total; ++n) {
			for (const bool keep : {true, false}) {
				sweep(plan, "before " + std::to_string(n), [n](FaultyStore& s) { s.die_before = {n}; }, keep);
				sweep(plan, "after " + std::to_string(n), [n](FaultyStore& s) { s.die_after = {n}; }, keep);
				tried += 2;
			}
		}
	}
	LAPILLI_CHECK(tried > 500);
}

LAPILLI_TEST("Cc stopped again while recovering still ends with one effect") {
	for (const auto& plan : plans()) {
		std::int64_t first = 0;	//起動の取引の次から
		std::int64_t total = 0;
		{
			Rig rig;
			first = rig.store.count + 1;
			total = play(rig, plan, true).transactions;
		}
		for (std::int64_t n = first; n <= total; ++n) {
			for (std::int64_t gap = 1; gap <= 5; ++gap) {
				sweep(plan, "before " + std::to_string(n) + " and +" + std::to_string(gap), [n, gap](FaultyStore& s) { s.die_before = {n, n + gap}; }, false);
			}
		}
	}
}
