// Domain: workflow-loops
// 見せ方・口・組み立て (計画の決定 89、spec/feature/workflow-loops.md 第 4・5 章)。
//   だれに何を見せるか、元が読めないときの見せ方、写しを決まった間隔で更新することを、口から通して確かめる。
#include "app/loops_runtime.hpp"
#include "config/env.hpp"
#include "auto_loop/store.hpp"
#include "http/loops_routes.hpp"
#include "interfaces/catalog.hpp"
#include "loops/definitions.hpp"
#include "loops/page.hpp"
#include "loops_support.hpp"
#include "nexus_inbound_support.hpp"
#include "sprints/ledger.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>
#include <stdexcept>

using namespace concordia;
using namespace concordia::test;

namespace {

http::RequestContext outsider(const std::string& user = {}) {
	http::RequestContext context;
	context.public_side = true;
	if (!user.empty()) context.viewer.user_id = user;
	return context;
}

pr::LocalPr review(const std::string& id, const std::string& check, const std::string& status = "open") {
	pr::LocalPr out;
	out.id = id;
	out.number = 7;
	out.repository = "LUDIARS/SecretRepo";
	out.title = "秘密の題";
	out.status = status;
	out.check_status = check;
	out.updated_at = "2026-12-25T03:00:00.000Z";
	return out;
}

struct World {
	Ledgers db;
	std::int64_t now = kNoon;
	std::vector<pr::LocalPr> prs;
	bool revisor_down = false;
	int revisor_reads = 0;
	std::vector<std::string> logs;
	std::unique_ptr<app::LoopsRuntime> runtime;
	http::RouteDeps deps;

	World() {
		app::LoopsRuntimeDeps view;
		view.open_db = [this] { return db.files.open(); };
		view.reviews = [this] {
			++revisor_reads;
			if (revisor_down) throw std::runtime_error("fetch failed");
			return prs;
		};
		view.now_ms = [this] { return now; };
		view.log = [this](const std::string& line) { logs.push_back(line); };
		runtime = std::make_unique<app::LoopsRuntime>(std::move(view));
		deps.nexus.owners = {{"site-a", "user-a"}, {"site-b", "user-b"}};
		deps.monitor.sites = [] { return std::vector<nexus::MachineSite>{{"site-a", "秘密の機械", std::nullopt, true}, {"site-b", "となりの機械", std::nullopt, true}}; };
		runtime->connect(deps);
	}
	Answer get(const std::string& path, const http::RequestContext& who = {}) const { return answer_of(http::handle_loops(deps.loops, InboundSites::request("GET", path), who)); }
	void look() const {
		runtime->look_at_ledgers();
		runtime->look_at_reviews();
	}
};

const Json& loop(const Json& body, std::string_view id) {
	const auto& rows = body.at("loops");
	return *std::ranges::find_if(rows, [&](const Json& row) { return row.at("id") == std::string(id); });
}

void add_site(Ledgers& db, const std::string& id) {
	const Json counts{{"waiting", 1}, {"processing", 0}, {"humanReply", 0}, {"implementedReview", 0}, {"failed", 0}, {"timedOut", 0}};
	const Json body{{"schemaVersion", 1}, {"switchedOn", true}, {"running", true}, {"stampede", false}, {"scope", "owner-personal-only"}, {"stopReasons", Json::array()}, {"projects", Json::array()},
		{"categories", Json::array()}, {"totals", counts}, {"slots", Json{{"used", 0}, {"limit", 3}}}, {"tasksState", "ready"}, {"claims", Json::array()}};
	db.run("INSERT INTO nexus_loop_sites (site_id, running, body, received_at) VALUES (?,1,?,?)", {id, body.dump(), kNoon});
}

} // namespace

LAPILLI_TEST("旗が切なら、画面は無い道のまま、口は 503") {
	const http::LoopRouteDeps off;
	LAPILLI_CHECK(!http::handle_loops(off, InboundSites::request("GET", "/loops"), InboundSites::admin()));
	for (const char* path : {"/v1/loops", "/v1/loops/revisor-pr/x"}) {
		const auto answer = http::handle_loops(off, InboundSites::request("GET", path), InboundSites::admin());
		LAPILLI_CHECK_EQ(answer.value().status, 503);
		LAPILLI_CHECK(answer->body.find("loops_unavailable") != std::string::npos);
	}
	app::LoopsRuntimeDeps bare;
	bare.now_ms = [] { return kNoon; };
	LAPILLI_CHECK_THROWS(app::LoopsRuntime(std::move(bare)));
}

LAPILLI_TEST("1 件ずつは管理者と手元だけ。ほかの人には件数だけで、名前は 1 つも出ない") {
	World world;
	world.db.create([](auto& raw) {
		auto_loop::ensure_schema(raw);
		sprints::ensure_schema(raw);
	});
	add_site(world.db, "site-a");
	add_site(world.db, "site-b");
	const auto projection = sprint_projection("s1", "acceptance");
	world.db.run("INSERT INTO sprint_dialogues (id, dialogue_key, projection) VALUES ('1',?,?)", {projection.at("dialogueKey"), projection.dump()});
	world.prs = {review("pr-1", "failed"), review("pr-2", "queued"), review("pr-3", "test_ok", "merged")};
	world.look();

	const auto local = world.get("/v1/loops").body;
	LAPILLI_CHECK_EQ(local.at("view"), "items");
	LAPILLI_CHECK_EQ(loop(local, "revisor-pr").at("items").size(), 2u);
	LAPILLI_CHECK_EQ(loop(local, "revisor-pr").at("counts"), Json::array({1, 1, 0, 0}));
	LAPILLI_CHECK_EQ(loop(local, "auto-loop").at("items").at(0).at("label"), "秘密の機械");
	LAPILLI_CHECK_EQ(world.get("/v1/loops", InboundSites::admin()).body.at("view"), "items");

	const auto theirs = world.get("/v1/loops", outsider("user-c"));
	LAPILLI_CHECK_EQ(theirs.status, 200);
	LAPILLI_CHECK_EQ(theirs.body.at("view"), "counts");
	LAPILLI_CHECK_EQ(theirs.body.at("maySeeItems"), false);
	LAPILLI_CHECK_EQ(loop(theirs.body, "revisor-pr").at("counts"), Json::array({1, 1, 0, 0}));
	for (const char* name : {"秘密", "SecretRepo", "となり", "site-", "pr-1", "actio:"}) LAPILLI_CHECK(theirs.body.dump().find(name) == std::string::npos);
	LAPILLI_CHECK_EQ(world.get("/v1/loops?view=items", outsider("user-c")).status, 403);

	//持ち主は、自分の拠点の 1 件だけが足される
	const auto own = world.get("/v1/loops", outsider("user-a")).body;
	LAPILLI_CHECK_EQ(loop(own, "auto-loop").at("items").size(), 1u);
	LAPILLI_CHECK_EQ(loop(own, "auto-loop").at("items").at(0).at("label"), "秘密の機械");
	LAPILLI_CHECK(loop(own, "revisor-pr").at("items").empty());
	const auto key = loop(own, "auto-loop").at("items").at(0).at("key").get<std::string>();
	LAPILLI_CHECK_EQ(world.get("/v1/loops/auto-loop/" + key, outsider("user-a")).status, 200);
	LAPILLI_CHECK_EQ(world.get("/v1/loops/auto-loop/" + key, outsider("user-b")).status, 404);
	LAPILLI_CHECK_EQ(world.get("/v1/loops/revisor-pr/pr-1", outsider("user-a")).status, 404);
	//管理者でも「件数だけ」に切り替えれば同じ形
	LAPILLI_CHECK(loop(world.get("/v1/loops?view=counts", InboundSites::admin()).body, "revisor-pr").at("items").empty());
}

LAPILLI_TEST("1 件の答えに、前の周と段の移りが出る") {
	World world;
	for (const char* check : {"running", "failed", "queued", "running"}) {
		world.prs = {review("pr/1", check)};
		world.prs[0].updated_at = "";
		world.look();
		world.now += 10 * kMinute;
	}
	const auto shown = world.get("/v1/loops/revisor-pr/pr%2F1").body;
	LAPILLI_CHECK_EQ(shown.at("item").at("lap"), 2);
	LAPILLI_CHECK_EQ(shown.at("item").at("lapCountedHere"), true);
	LAPILLI_CHECK_EQ(shown.at("item").at("step"), 1);
	LAPILLI_CHECK_EQ(shown.at("item").at("enteredAt"), kNoon + 30 * kMinute);
	LAPILLI_CHECK_EQ(shown.at("laps"), Json::array({Json{{"number", 1}, {"startedAt", kNoon}, {"endedAt", kNoon + 20 * kMinute}}}));
	LAPILLI_CHECK_EQ(shown.at("steps").size(), 4u);
	LAPILLI_CHECK_EQ(shown.at("steps").at(2).at("reason"), "new_lap");
	LAPILLI_CHECK_EQ(shown.at("recordedFrom"), kNoon);
	LAPILLI_CHECK_EQ(world.get("/v1/loops/revisor-pr/none").status, 404);
	LAPILLI_CHECK_EQ(world.get("/v1/loops/github-issue/1").status, 404);
	LAPILLI_CHECK_EQ(world.get("/v1/loops?workflow=none").status, 400);
	LAPILLI_CHECK_EQ(world.get("/v1/loops?view=all").status, 400);
	LAPILLI_CHECK_EQ(world.get("/v1/loops?workflow=sprint").body.at("loops").size(), 1u);
	LAPILLI_CHECK_EQ(http::handle_loops(world.deps.loops, InboundSites::request("POST", "/v1/loops"), InboundSites::admin())->status, 405);
	//マージされたら一覧から消え、記録には最後の移りが残る
	world.prs = {review("pr/1", "test_ok", "merged")};
	world.look();
	LAPILLI_CHECK(loop(world.get("/v1/loops").body, "revisor-pr").at("items").empty());
	LAPILLI_CHECK_EQ(loops::StepStore(world.db.files.open()).history("revisor-pr", "pr/1").back().step, "merged");
}

LAPILLI_TEST("Revisor が落ちていても、ほかは見え、PR は最後の段のまま「不明」になる") {
	World world;
	world.db.create([](auto& raw) { sprints::ensure_schema(raw); });
	world.prs = {review("pr-1", "running")};
	world.look();
	world.revisor_down = true;
	world.now += kHour;
	world.look();
	world.look();
	const auto body = world.get("/v1/loops").body;
	const auto& pr = loop(body, "revisor-pr");
	LAPILLI_CHECK_EQ(pr.at("readable"), false);
	LAPILLI_CHECK_EQ(pr.at("readAt"), kNoon);
	LAPILLI_CHECK_EQ(pr.at("items").at(0).at("condition"), "unknown");
	LAPILLI_CHECK_EQ(pr.at("items").at(0).at("code"), "running");
	LAPILLI_CHECK_EQ(loop(body, "sprint").at("readable"), true);
	LAPILLI_CHECK_EQ(loop(body, "sprint").at("used"), true);
	LAPILLI_CHECK_EQ(loop(body, "daily-goal").at("used"), false);
	//同じ失敗を繰り返し書かない
	LAPILLI_CHECK_EQ(std::ranges::count_if(world.logs, [](const std::string& line) { return line.find("revisor-pr") != std::string::npos; }), 1);
	world.revisor_down = false;
	world.look();
	LAPILLI_CHECK_EQ(loop(world.get("/v1/loops").body, "revisor-pr").at("items").at(0).at("condition"), "moving");
}

LAPILLI_TEST("画面を開いても元は読みに行かず、DB は変わったときと 1 分ごとだけ読む") {
	World world;
	world.db.create([](auto& raw) { sprints::ensure_schema(raw); });
	world.look();
	const auto sprints_seen = [&] { return loop(world.get("/v1/loops").body, "sprint"); };
	const auto first = sprints_seen().at("readAt");
	for (int i = 0; i < 5; ++i) world.get("/v1/loops");
	LAPILLI_CHECK_EQ(world.revisor_reads, 1);
	world.now += 10'000;
	world.runtime->look_at_ledgers();
	LAPILLI_CHECK_EQ(sprints_seen().at("readAt"), first);
	const auto projection = sprint_projection("s1", "planning");
	world.db.run("INSERT INTO sprint_dialogues (id, dialogue_key, projection) VALUES ('1',?,?)", {projection.at("dialogueKey"), projection.dump()});
	world.runtime->look_at_ledgers();
	LAPILLI_CHECK_EQ(sprints_seen().at("items").size(), 1u);
	world.now += kMinute;
	world.runtime->look_at_ledgers();
	LAPILLI_CHECK_EQ(sprints_seen().at("readAt"), world.now);
	//元の台帳が読めない形でも、ほかの物と画面は動く
	world.db.run("UPDATE sprint_dialogues SET projection='{'");
	world.look();
	LAPILLI_CHECK_EQ(sprints_seen().at("readable"), false);
	LAPILLI_CHECK_EQ(sprints_seen().at("items").size(), 1u);
}

LAPILLI_TEST("運営エンジンは、つないだときだけ出る") {
	World world;
	world.look();
	LAPILLI_CHECK_EQ(loop(world.get("/v1/loops").body, "ana-flow").at("used"), false);
	world.runtime->use_ana([] { return Json{{"runs", Json::array({Json{{"id", "run-1"}, {"title", "仕事"}, {"project", "Cc"}, {"status", "waiting_person"}, {"visits", 1}}})}}; });
	world.look();
	LAPILLI_CHECK_EQ(loop(world.get("/v1/loops").body, "ana-flow").at("items").at(0).at("condition"), "human");
}

LAPILLI_TEST("画面は自分のスクリプトだけを動かし、止める・進める操作を持たない") {
	World world;
	const auto response = http::handle_loops(world.deps.loops, InboundSites::request("GET", "/loops"), outsider());
	LAPILLI_CHECK_EQ(response->status, 200);
	const auto& html = response->body;
	const auto from = html.find("<script>") + 8;
	const auto script = html.substr(from, html.find("</script>") - from);
	const auto policy = std::ranges::find_if(response->headers, [](const auto& header) { return header.first == "content-security-policy"; });
	LAPILLI_CHECK(policy != response->headers.end());
	LAPILLI_CHECK(policy->second.find("'sha256-" + lapilli::crypto::base64_encode(lapilli::crypto::sha256_raw(script)) + "'") != std::string::npos);
	LAPILLI_CHECK(script.find("POST") == std::string::npos);
	LAPILLI_CHECK(html.find("\r") == std::string::npos);
	for (const auto& operation : interfaces::catalog()) {
		if (std::string_view(operation.group) == "loops") LAPILLI_CHECK(operation.level == interfaces::Level::Read);
	}
}

LAPILLI_TEST("制御口は管理者と手元だけ。pause で観測が止まり、advance で 1 回だけ進む") {
	World world;
	world.prs = {review("pr-1", "running")};
	const auto post = [&](const std::string& body, const http::RequestContext& who) {
		return answer_of(http::handle_loops(world.deps.loops, InboundSites::request("POST", "/v1/loops/control", body), who));
	};
	//公開側の人は読めても制御できない
	LAPILLI_CHECK_EQ(post(R"({"action":"pause"})", outsider("user-a")).status, 403);
	LAPILLI_CHECK_EQ(post(R"({"action":"bogus"})", InboundSites::admin()).status, 400);
	LAPILLI_CHECK_EQ(post("not json", InboundSites::admin()).status, 400);

	const auto paused = post(R"({"action":"pause"})", InboundSites::admin());
	LAPILLI_CHECK_EQ(paused.status, 200);
	LAPILLI_CHECK_EQ(paused.body.at("paused"), true);
	LAPILLI_CHECK(world.runtime->paused());
	//まだ 1 度も読んでいないので写しは空。定期の読み取りは pause 中は走らない (runtime の定期側で止める)
	LAPILLI_CHECK(loop(world.get("/v1/loops").body, "revisor-pr").at("items").empty());
	//advance は止まったままでも 1 回だけ読む
	const auto advanced = post(R"({"action":"advance"})", InboundSites::admin());
	LAPILLI_CHECK_EQ(advanced.body.at("paused"), true);
	LAPILLI_CHECK_EQ(loop(world.get("/v1/loops").body, "revisor-pr").at("items").size(), 1u);
	//resume で再開し、状態も読める
	const auto resumed = post(R"({"action":"resume"})", InboundSites::admin());
	LAPILLI_CHECK_EQ(resumed.body.at("paused"), false);
	const auto state = answer_of(http::handle_loops(world.deps.loops, InboundSites::request("GET", "/v1/loops/control"), InboundSites::admin()));
	LAPILLI_CHECK_EQ(state.body.at("paused"), false);
	LAPILLI_CHECK_EQ(answer_of(http::handle_loops(world.deps.loops, InboundSites::request("GET", "/v1/loops/control"), outsider())).status, 403);
}

LAPILLI_TEST("CONCORDIA_LOOPS の旗は既定で入り、0 で切れ、誤りは止める") {
	LAPILLI_CHECK(config::read_switch_default_on(config::MapEnv{}, "CONCORDIA_LOOPS"));
	LAPILLI_CHECK(config::read_switch_default_on(config::MapEnv{{{"CONCORDIA_LOOPS", "1"}}}, "CONCORDIA_LOOPS"));
	LAPILLI_CHECK(!config::read_switch_default_on(config::MapEnv{{{"CONCORDIA_LOOPS", "0"}}}, "CONCORDIA_LOOPS"));
	LAPILLI_CHECK_THROWS(config::read_switch_default_on(config::MapEnv{{{"CONCORDIA_LOOPS", "yes"}}}, "CONCORDIA_LOOPS"));
}
