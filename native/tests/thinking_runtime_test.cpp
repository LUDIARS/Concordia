// Domain: delegated-thinking
// 考える仕事の台帳を、ワーカーの道につなぐ所。一覧と道は偽物、台帳は本物。通しは tests/e2e/session_run_loop.mjs
#include "app/thinking_runtime.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

const std::string kClaim(43, 'a');

struct World {
	TempDb files;
	int ids = 0;
	Json tokens = Json::array();
	app::ThinkingRuntime runtime{files.open(), {[] { return std::int64_t{1'798'600'000'000}; }, [this] { return "00000000-0000-4000-8000-00000000000" + std::to_string(++ids); }}, nullptr, {}};

	void token(const std::string& name, bool thinking) { tokens.push_back(Json{{"service", name}, {"thinking", thinking}}); }
	std::optional<thinking::Reply> ask() {
		thinking::Work work;
		work.feature = "knowledge-search";
		work.key = "1";
		work.prompt = "問い";
		return runtime.ledger().ask(work);
	}
	session_runs::CallAnswer next(const std::string& worker, const std::string& claim = kClaim) { return runtime.carry(worker, Json{{"op", "next"}, {"claim", claim}}.dump()); }
};

} // namespace

LAPILLI_TEST("a work is taken in only while some token is trusted with thinking") {
	World world;
	const auto closed = [&] {
		const auto reply = world.ask();
		return reply && reply->outcome == thinking::Outcome::Unavailable && reply->reason == "closed";
	};
	LAPILLI_CHECK(closed());	//道をつなぐ前
	world.runtime.serve([&] { return world.tokens; });
	LAPILLI_CHECK(closed());
	world.token("concordia_worker_a", false);
	LAPILLI_CHECK(closed());
	world.token("concordia_worker_b", true);
	LAPILLI_CHECK(!world.runtime.ledger().unavailable());
	LAPILLI_CHECK(!world.ask());
	LAPILLI_CHECK_EQ(world.runtime.ledger().view().at("waiting").get<int>(), 1);
}

LAPILLI_TEST("the ledger answers what a worker carried, under the name the route verified") {
	World world;
	world.token("concordia_worker_b", true);
	world.runtime.serve([&] { return world.tokens; });
	LAPILLI_CHECK(!world.ask());
	const auto work = world.next("concordia_worker_b").body.at("work");
	LAPILLI_CHECK_EQ(work.at("feature").get<std::string>(), std::string("knowledge-search"));
	const Json part{{"op", "part"}, {"claim", kClaim}, {"id", work.at("id")}, {"part", 0}, {"worker", "concordia_worker_b"}};
	LAPILLI_CHECK_EQ(world.runtime.carry("concordia_worker_c", part.dump()).status, 404);	//本文で名乗っても変わらない
	LAPILLI_CHECK_EQ(world.runtime.carry("concordia_worker_b", part.dump()).status, 200);
	LAPILLI_CHECK(world.next("concordia_worker_b", std::string(43, 'b')).body.at("work").is_null());	//1 件は 1 度だけ
	for (const std::string bad : {"", "{", "[]", "null", "\"next\"", "{}", R"({"op":1,"claim":2})", R"({"op":"next","claim":"short"})"}) LAPILLI_CHECK_EQ(world.runtime.carry("concordia_worker_b", bad).status, 400);
}
