// Domain: workflow-loops
// 段の移りと周の数え方・記録・元の台帳の読み取り (計画の決定 89、spec/feature/workflow-loops.md)。
//   C++ 版で作った機能なので、手で書いた場合で見る。元の表は、それぞれの持ち主の ensure で作り、列の食い違いをここで見つける。
#include "auto_loop/store.hpp"
#include "bounty/store.hpp"
#include "conflux/merge_return.hpp"
#include "cron/instructions.hpp"
#include "daily_goals/store.hpp"
#include "desk/repository.hpp"
#include "director/store.hpp"
#include "federation/task_store.hpp"
#include "github_issues/store.hpp"
#include "knowledge/store.hpp"
#include "loops/definitions.hpp"
#include "loops/path_counts.hpp"
#include "loops/readers.hpp"
#include "loops/step_store.hpp"
#include "loops_support.hpp"
#include "management/event_log.hpp"
#include "projects/registry.hpp"
#include "proposals/store.hpp"
#include "release/confirm_runs.hpp"
#include "sprints/ledger.hpp"
#include "taskflow/repository.hpp"

#include <lapilli/test/check.hpp>

#include <set>

using namespace concordia;
using namespace concordia::test;
using loops::Condition;
using loops::Recorded;

namespace {

const loops::Workflow& flow(std::string_view id) { return *loops::find_workflow(id); }

Recorded row(std::int64_t turn, std::int64_t lap, const std::string& step, const std::string& reason, std::int64_t at) { return {turn, lap, step, reason, at}; }

pr::LocalPr review(const std::string& id, const std::string& check, const std::string& status = "open") {
	pr::LocalPr out;
	out.id = id;
	out.number = 128;
	out.repository = "LUDIARS/Concordia";
	out.title = "秘密の題";
	out.status = status;
	out.check_status = check;
	out.updated_at = "2026-12-25T03:00:00.000Z";	//kNoon
	return out;
}

Json loop_body(const Json& totals, bool running = true, bool switched_on = true) {
	Json counts{{"waiting", 0}, {"processing", 0}, {"humanReply", 0}, {"implementedReview", 0}, {"failed", 0}, {"timedOut", 0}};
	counts.update(totals);
	return Json{{"schemaVersion", 1}, {"switchedOn", switched_on}, {"running", running}, {"stampede", false}, {"scope", "owner-personal-only"}, {"stopReasons", Json::array()}, {"projects", Json::array()},
		{"categories", Json::array()}, {"totals", counts}, {"slots", Json{{"used", 0}, {"limit", 3}}}, {"tasksState", "ready"}, {"claims", Json::array()}};
}

struct LoopTables : Ledgers {
	LoopTables() { create([](auto& db) { auto_loop::ensure_schema(db); }); }
	void site(const std::string& id, const Json& body, std::int64_t at = kNoon) {
		run("INSERT INTO nexus_loop_sites (site_id, running, body, received_at) VALUES (?,1,?,?) ON CONFLICT(site_id) DO UPDATE SET body=excluded.body, received_at=excluded.received_at", {id, body.dump(), at});
	}
	void claim(const std::string& site, const std::string& id, const std::string& state, std::int64_t from, std::int64_t to) {
		run("INSERT INTO nexus_loop_claims VALUES (?,'Cc','v1',?,?,NULL,?,?,?)", {"actio:" + id, site, id, state, from, to});
	}
	loops::Item only(std::int64_t now = kNoon) {
		const auto items = read([&](org::Tx& tx) { return loops::read_auto_loop(tx, [](const std::string& id) { return "PC " + id; }, now); });
		LAPILLI_CHECK_EQ(items->size(), 1u);
		return items->front();
	}
};

} // namespace

LAPILLI_TEST("段の表は 8 つと 8 つで、段の名前は 1 つのワークフローの中で重ならない") {
	std::size_t round = 0;
	std::set<std::string_view> ids;
	for (const auto& workflow : loops::workflows()) {
		round += workflow.loops ? 1 : 0;
		LAPILLI_CHECK(ids.insert(workflow.id).second);
		LAPILLI_CHECK(workflow.steps.size() >= 3);
		std::set<std::string_view> codes;
		for (const auto& step : workflow.steps) {
			for (const auto& code : step.codes) LAPILLI_CHECK(codes.insert(code).second);
		}
		for (const auto& list : {workflow.lap_ends, workflow.lap_begins}) {
			for (const auto& code : list) LAPILLI_CHECK(workflow.position(code).has_value());
		}
	}
	LAPILLI_CHECK_EQ(round, 8u);
	LAPILLI_CHECK_EQ(ids.size(), 16u);
}

LAPILLI_TEST("PR は、落ちた後の再審査で次の周に入る。合格の後の審査し直しも数える") {
	const auto& pr = flow(loops::id::kReview);
	std::optional<Recorded> last;
	std::vector<std::string> seen;
	std::int64_t at = kNoon;
	for (const char* code : {"queued", "running", "running", "failed", "queued", "running", "action_required", "running", "test_ok", "queued", "test_ok", "merged"}) {
		at += kMinute;
		auto next = loops::next_record(pr, last, item("p", code), at);
		if (!next) continue;
		seen.push_back(std::to_string(next->lap) + " " + next->step + " " + next->reason);
		last = next;
	}
	const std::vector<std::string> expected = {"1 queued first_seen", "1 running advanced", "1 failed changed", "2 queued new_lap", "2 running advanced", "2 action_required changed", "3 running new_lap",
		"3 test_ok advanced", "4 queued new_lap", "4 test_ok advanced", "4 merged advanced"};
	LAPILLI_CHECK(seen == expected);
}

LAPILLI_TEST("元の台帳が数えた周を使い、戻りと、今より先の時刻を正しく残す") {
	const auto& gen5 = flow(loops::id::kGen5);
	auto now_at = item("ICE", "4", kNoon);
	now_at.lap = 3;
	const auto back = loops::next_record(gen5, row(5, 3, "6", "advanced", kNoon - kHour), now_at, kNoon + kMinute);
	LAPILLI_CHECK(back == row(6, 3, "4", "went_back", kNoon));
	//同じ段のまま周だけが進む (デイリーゴールの確認)
	auto checked = item("g", "running", kNoon);
	checked.lap = 6;
	LAPILLI_CHECK(loops::next_record(flow(loops::id::kDailyGoal), row(1, 5, "running", "first_seen", kNoon - kHour), checked, kNoon) == row(2, 6, "running", "new_lap", kNoon));
	//時計のずれた元の台帳でも、記録は今より後にならず、前の行より前にもならない
	LAPILLI_CHECK_EQ(loops::next_record(gen5, std::nullopt, item("a", "1", kNoon + kDay), kNoon)->at, kNoon);
	LAPILLI_CHECK_EQ(loops::next_record(gen5, row(1, 1, "1", "first_seen", kNoon), item("a", "2", kNoon - kDay), kNoon + 1)->at, kNoon);
	//終わった物は、前に見ていたときだけ残す
	auto merged = item("p", "merged");
	merged.ended = true;
	LAPILLI_CHECK(!loops::next_record(flow(loops::id::kReview), std::nullopt, merged, kNoon));
}

LAPILLI_TEST("記録は移った物だけを足し、同じ移りを 2 度書かない。周の長さが出て、90 日で消える") {
	Ledgers db;
	loops::StepStore steps(db.files.open());
	loops::StepStore other(db.files.open());	//同じ DB を見る別のプロセス
	const auto& pr = flow(loops::id::kReview);
	const auto record = [&](loops::StepStore& store, const char* code, std::int64_t at) { return store.record(pr, {item("p-1", code, at)}, at); };
	record(steps, "running", kNoon);
	record(other, "running", kNoon + kMinute);
	record(steps, "failed", kNoon + 42 * kMinute);
	record(other, "queued", kNoon + 50 * kMinute);
	LAPILLI_CHECK_EQ(record(steps, "queued", kNoon + 51 * kMinute).at("p-1").turn, 3);
	//知らない状態は残さない
	LAPILLI_CHECK_EQ(record(steps, "unknown", kNoon + 52 * kMinute).at("p-1").step, "queued");
	const auto rows = steps.history(pr.id, "p-1");
	LAPILLI_CHECK_EQ(rows.size(), 3u);
	const std::vector<loops::PastLap> first = {{1, kNoon, kNoon + 50 * kMinute}};
	LAPILLI_CHECK(loops::past_laps(rows) == first);

	//題・人・拠点を入れる列は無い
	const auto columns = db.files.open().table_columns("loop_steps");
	const std::vector<std::string> expected = {"workflow", "run_key", "turn", "project", "lap", "from_step", "to_step", "reason", "at"};
	LAPILLI_CHECK(columns == expected);

	LAPILLI_CHECK_EQ(steps.sweep(kNoon + 90 * kDay), 0);
	LAPILLI_CHECK_EQ(steps.sweep(kNoon + 90 * kDay + kHour), 3);
	LAPILLI_CHECK(steps.history(pr.id, "p-1").empty());
}

LAPILLI_TEST("Revisor の状態を、だれの番かに写す") {
	auto asked = review("q", "action_required");
	asked.human_question = "どちらにしますか";
	const auto items = loops::review_items({review("a", "queued"), review("b", "running"), review("c", "failed"), review("d", "action_required"), asked, review("e", "test_ok"), review("f", "bypassed"), review("g", "test_ok", "merged")});
	std::vector<std::string> seen;
	for (const auto& one : items) seen.push_back(one.key + " " + std::string(loops::name_of(one.condition)) + " " + one.who + (one.ended ? " 終わり" : ""));
	const std::vector<std::string> expected = {"a moving Revisor", "b moving Revisor", "c moving 作った側", "d human 作った側", "q human 作った側の人", "e moving Revisor か、マージする人", "f unknown 分かりません", "g moving  終わり"};
	LAPILLI_CHECK(seen == expected);
	LAPILLI_CHECK_EQ(items[0].label, "Concordia #128");
	LAPILLI_CHECK_EQ(items[0].changed_at.value(), kNoon);
	for (const auto& one : items) LAPILLI_CHECK(one.what.find("秘密") == std::string::npos);
}

LAPILLI_TEST("オートループは、持っている作業・人の返事・待ち・途絶えを見分ける") {
	LoopTables db;
	db.site("site-a", loop_body(Json{{"waiting", 4}}));
	LAPILLI_CHECK_EQ(db.only().code, "waiting");
	LAPILLI_CHECK(db.only().condition == Condition::moving);
	LAPILLI_CHECK_EQ(db.only().label, "PC site-a");
	LAPILLI_CHECK(db.only().key.starts_with("site-") && db.only().key.find("site-a") == std::string::npos);
	db.site("site-a", loop_body(Json{{"waiting", 4}, {"humanReply", 1}}));
	LAPILLI_CHECK_EQ(db.only().code, "humanReply");
	LAPILLI_CHECK(db.only().condition == Condition::human);
	//今日終わった 2 件の次は 3 件め。昨日の分は数えない
	db.claim("site-a", "old", "completed", kNoon - 30 * kHour, kNoon - 29 * kHour);
	db.claim("site-a", "one", "completed", kNoon - 3 * kHour, kNoon - 2 * kHour);
	db.claim("site-a", "two", "failed", kNoon - 2 * kHour, kNoon - kHour);
	db.claim("site-a", "now", "held", kNoon - 18 * kMinute, kNoon - 18 * kMinute);
	const auto held = db.only();
	LAPILLI_CHECK_EQ(held.code, "held");
	LAPILLI_CHECK_EQ(held.lap.value(), 3);
	LAPILLI_CHECK_EQ(held.since.value(), kNoon - 18 * kMinute);
	const std::vector<loops::PastLap> past = {{1, kNoon - 3 * kHour, kNoon - 2 * kHour}, {2, kNoon - 2 * kHour, kNoon - kHour}};
	LAPILLI_CHECK(held.past == past);
	//結果の分からない作業は人が空ける
	db.run("UPDATE nexus_loop_claims SET state='unknown' WHERE claim_id='now'");
	LAPILLI_CHECK(db.only().condition == Condition::human);
	//報告が途絶えたら、最後の内容のまま「不明」
	LAPILLI_CHECK(db.only(kNoon + 16 * kMinute).condition == Condition::unknown);
	db.run("DELETE FROM nexus_loop_claims");
	db.site("site-a", loop_body(Json::object(), false, false));
	LAPILLI_CHECK(db.only().condition == Condition::resting);
	db.site("site-a", Json{{"schemaVersion", 0}});
	LAPILLI_CHECK(db.only().condition == Condition::unknown);
}

LAPILLI_TEST("スプリントは同じチームの何本めかを数え、保留と終わりを分ける") {
	Ledgers db;
	LAPILLI_CHECK(!db.read([](org::Tx& tx) { return loops::read_sprints(tx); }));	//表が無ければ「使っていない」
	db.create([](auto& raw) { sprints::ensure_schema(raw); });
	int serial = 0;
	const auto add = [&](const Json& projection) { db.run("INSERT INTO sprint_dialogues (id, dialogue_key, projection) VALUES (?,?,?)", {std::to_string(++serial), projection.at("dialogueKey"), projection.dump()}); };
	add(sprint_projection("s1", "next_planning", false, true));
	add(sprint_projection("s2", "acceptance"));
	add(sprint_projection("s3", "planning", true));
	const auto items = *db.read([](org::Tx& tx) { return loops::read_sprints(tx); });
	LAPILLI_CHECK_EQ(items.size(), 3u);
	LAPILLI_CHECK(items[0].ended && items[0].code == "closed");
	LAPILLI_CHECK(items[1].condition == Condition::human);
	LAPILLI_CHECK_EQ(items[1].lap.value(), 2);
	LAPILLI_CHECK_EQ(items[1].family, "actio:team:");
	LAPILLI_CHECK(items[2].condition == Condition::resting);

	//鍵はスプリントごとに変わるが、前の周はチームでまとめて出る
	loops::StepStore steps(db.files.open());
	const auto& sprint = flow(loops::id::kSprint);
	auto first = item("actio:team:s1", "planning", kNoon);
	first.lap = 1;
	auto second = item("actio:team:s2", "planning", kNoon + 7 * kDay);
	second.lap = 2;
	auto neighbour = item("actio:team-b:s9", "planning", kNoon);
	neighbour.lap = 1;
	steps.record(sprint, {first, neighbour}, kNoon);
	steps.record(sprint, {second}, kNoon + 7 * kDay);
	const std::vector<loops::PastLap> past = {{1, kNoon, kNoon + 7 * kDay}};
	LAPILLI_CHECK(steps.family_laps(sprint.id, "actio:team:") == past);
}

LAPILLI_TEST("デイリーゴールは、投稿・見守り・まとめ・記録の 4 段") {
	Ledgers db;
	db.create([](auto& raw) { daily_goals::ensure_schema(raw); });
	const auto read = [&](std::int64_t now) { return *db.read([&](org::Tx& tx) { return loops::read_daily_goals(tx, "04:00", 60, now); }); };
	LAPILLI_CHECK(read(kNoon).empty());
	db.run("INSERT INTO daily_goals (id, date, project, repo_path, goal_text, acceptance, actio_task_ids, permissions, confirmed_by, confirmed_at, status, created_at, updated_at) "
		   "VALUES ('g','2026-12-25','Cc','','秘密の目標','[]','[]','{}','{}',?,'running',0,0)", {kNoon - 5 * kHour});
	db.run("INSERT INTO daily_goal_checkpoints (id, goal_id, at, kind, evidence) VALUES ('c1','g',?,'judgment','{}'),('c2','g',?,'judgment','{}')", {kNoon - 72 * kMinute, kNoon - 12 * kMinute});
	const auto watching = read(kNoon).front();
	LAPILLI_CHECK_EQ(watching.code, "running");
	LAPILLI_CHECK_EQ(watching.lap.value(), 2);
	LAPILLI_CHECK_EQ(watching.since.value(), kNoon - 12 * kMinute);
	LAPILLI_CHECK(watching.condition == Condition::moving);
	LAPILLI_CHECK(watching.label.find("秘密") == std::string::npos);
	//確認が 2 回分より長く来なければ遅れ
	LAPILLI_CHECK(read(kNoon + 2 * kHour).front().condition == Condition::late);
	db.run("UPDATE daily_goals SET status='achieved'");
	db.run("INSERT INTO daily_goal_days (business_date, close_state, diary_state, note_state, error, updated_at) VALUES ('2026-12-24','summarized','unwritten','written','届かない',?)", {kNoon});
	db.run("INSERT INTO daily_goal_days (business_date, close_state, diary_state, note_state, updated_at) VALUES ('2026-12-23','posted','written','written',?)", {kNoon});
	const auto days = read(kNoon);
	LAPILLI_CHECK_EQ(days.size(), 1u);
	LAPILLI_CHECK_EQ(days.front().code, "summarized");
	LAPILLI_CHECK(days.front().condition == Condition::late);
}

LAPILLI_TEST("定時ジョブは最後の指令だけを見せ、送り直しを遅れとする") {
	Ledgers db;
	db.create([](auto& raw) { cron::ensure_schema(raw); });
	const auto read = [&](std::int64_t now) { return *db.read([&](org::Tx& tx) { return loops::read_cron_jobs(tx, 180, now); }); };
	const auto send = [&](const std::string& id, const std::string& status, int sends, std::int64_t at) {
		db.run("INSERT INTO agent_instructions (id, agent, type, title, body, status, created_at, finished_at) VALUES (?,'dots','cron','t','秘密',?,'2026-12-25T03:00:00Z','2026-12-25T03:00:00Z')", {id, status});
		db.run("INSERT INTO cron_agent_deliveries (instruction_id, job, sends, last_sent_at) VALUES (?,'deps-sweep-daily',?,?)", {id, sends, at});
	};
	send("i-1", "failed", 3, kNoon - kDay);
	LAPILLI_CHECK(read(kNoon).front().condition == Condition::resting);
	send("i-2", "pending", 1, kNoon);
	LAPILLI_CHECK_EQ(read(kNoon).size(), 1u);
	LAPILLI_CHECK_EQ(read(kNoon).front().key, "deps-sweep-daily:i-2");
	LAPILLI_CHECK_EQ(read(kNoon).front().label, "日次依存関係点検");
	LAPILLI_CHECK(read(kNoon).front().condition == Condition::moving);
	LAPILLI_CHECK_EQ(read(kNoon).front().due_at.value(), kNoon + 30 * kMinute);
	db.run("UPDATE cron_agent_deliveries SET sends=2 WHERE instruction_id='i-2'");
	LAPILLI_CHECK(read(kNoon).front().condition == Condition::late);
	LAPILLI_CHECK_EQ(read(kNoon).front().lap.value(), 2);
}

LAPILLI_TEST("朝の棚卸しは、答え待ちの残る前の日も見せる") {
	Ledgers db;
	db.create([](auto& raw) { taskflow::ensure_triage_schema(raw); });
	const auto read = [&](std::int64_t now) { return *db.read([&](org::Tx& tx) { return loops::read_triage(tx, now); }); };
	db.run("INSERT INTO actio_triage_days (date, started, report) VALUES ('2026-12-23',0,'{}'),('2026-12-24',0,'{}'),('2026-12-25',?,NULL)", {kNoon});
	db.run("INSERT INTO actio_triage_proposals (id, date, plan, decision) VALUES ('a','2026-12-24','{}','pending'),('b','2026-12-24','{}','held'),('c','2026-12-23','{}','finished')");
	auto days = read(kNoon + kMinute);
	LAPILLI_CHECK_EQ(days.size(), 2u);
	LAPILLI_CHECK_EQ(days[0].code, "reading");
	LAPILLI_CHECK(read(kNoon + kHour)[0].condition == Condition::late);
	LAPILLI_CHECK_EQ(days[1].key, "2026-12-24");
	LAPILLI_CHECK(days[1].condition == Condition::human);
	db.run("UPDATE actio_triage_proposals SET decision='applying' WHERE id='a'");
	LAPILLI_CHECK_EQ(read(kNoon)[1].code, "applying");
	db.run("UPDATE actio_triage_days SET report='{}'");
	db.run("UPDATE actio_triage_proposals SET decision='finished'");
	days = read(kNoon);
	LAPILLI_CHECK_EQ(days.size(), 1u);
	LAPILLI_CHECK(days[0].condition == Condition::resting);
}

LAPILLI_TEST("Gen5 は段の記録の時刻と周を使い、決まった時間を過ぎたら遅れとする") {
	Ledgers db;
	db.create([](auto& raw) {
		projects::ensure_project_codes_schema(raw);
		conflux::ensure_conflux_schema(raw);
	});
	const management::EventLog log(db.files.open());
	db.run("INSERT INTO project_codes (code, project, repo_path, added_by, created_at, updated_at) VALUES ('ICE','Ice','/x','t',0,0),('Cc','Concordia','/y','t',0,0)");
	int serial = 0;
	const auto event = [&](const char* source, const char* kind, const std::string& summary, std::int64_t at) {
		db.run("INSERT INTO management_events (event_key, source, kind, project_code, origin, summary, observed_at, created_at) VALUES (?,?,?,'ICE','ai',?,?,?)", {std::to_string(++serial), source, kind, summary, at, at});
	};
	event("cc", "gen5-cycle", "周回 1 を開始 (なし→1)", kNoon - 10 * kDay);
	event("cc", "gen5-cycle", "周回 2 を開始 (8→1)", kNoon - 4 * kDay);
	event("cc", "gen5-stage", "6→7", kNoon - 6 * kHour);
	event("cc", "gen5-implement-started", "実装", kNoon - 6 * kHour);
	event("cc", "gen5-review-started", "審査", kNoon - 5 * kHour);
	const gen5::SqliteGen5Store store(db.files.open());
	const auto items = loops::read_gen5(store, kNoon);
	LAPILLI_CHECK_EQ(items.size(), 1u);	//知らせの無い Cc は出ない
	LAPILLI_CHECK_EQ(items[0].code, "7");
	LAPILLI_CHECK_EQ(items[0].lap.value(), 2);
	LAPILLI_CHECK_EQ(items[0].since.value(), kNoon - 6 * kHour);
	LAPILLI_CHECK_EQ(items[0].due_at.value(), kNoon + 19 * kHour);
	LAPILLI_CHECK(items[0].condition == Condition::moving);
	LAPILLI_CHECK(loops::read_gen5(store, kNoon + 20 * kHour)[0].condition == Condition::late);
	const std::vector<loops::PastLap> past = {{1, kNoon - 10 * kDay, kNoon - 4 * kDay}};
	LAPILLI_CHECK(db.read([](org::Tx& tx) { return loops::gen5_laps(tx, {"ICE"}); }) == past);
}

LAPILLI_TEST("運営エンジンの一覧を写す") {
	const auto run = [](const char* id, const char* status, const Json& more = Json::object()) {
		Json out{{"id", id}, {"title", "仕事"}, {"project", "Cc"}, {"flow", "f"}, {"flowSummary", "流れ"}, {"status", status}, {"state", "s"}, {"stateText", "審査を頼む"}, {"stalled", false}, {"unsure", false},
			{"updatedAt", "2026-12-25T03:00:00.000Z"}, {"enteredAt", "2026-12-25T02:00:00.000Z"}, {"visits", 2}};
		out.update(more);
		return out;
	};
	const auto items = loops::ana_items(Json{{"runs", Json::array({run("a", "running"), run("b", "running", Json{{"stalled", true}}), run("c", "running", Json{{"unsure", true}}), run("d", "waiting_person"), run("e", "paused"), run("f", "completed")})}});
	std::vector<std::string> seen;
	for (const auto& one : items) seen.push_back(one.key + " " + one.code + " " + std::string(loops::name_of(one.condition)) + (one.ended ? " 終わり" : ""));
	const std::vector<std::string> expected = {"a ask moving", "b ask late", "c probe unknown", "d person human", "e person resting", "f completed moving 終わり"};
	LAPILLI_CHECK(seen == expected);
	LAPILLI_CHECK_EQ(items[0].lap.value(), 2);
	LAPILLI_CHECK_EQ(items[0].since.value(), kNoon - kHour);
	LAPILLI_CHECK(items[0].what.ends_with("。") && !items[0].what.ends_with("。。"));
	LAPILLI_CHECK(!flow(loops::id::kAna).ordered);	//段の順はフローごとに違うので、通ったようには塗らない
}

LAPILLI_TEST("通り抜ける物を段ごとに数え、外れた物を別に数える") {
	Ledgers db;
	const auto count = [&](std::string_view id) { return db.read([&](org::Tx& tx) { return loops::count_path(tx, id, kNoon); }); };
	for (const auto& workflow : loops::workflows()) {
		if (!workflow.loops) LAPILLI_CHECK(!count(workflow.id));	//表が無ければ「使っていない」
	}
	LAPILLI_CHECK_THROWS(count(loops::id::kGen5));
	db.create([](auto& raw) {
		github_issues::ensure_schema(raw);
		bounty::ensure_schema(raw);
		desk::ensure_desk_schema(raw);
		proposals::ensure_schema(raw);
		knowledge::ensure_schema(raw);
		release::ensure_confirm_schema(raw);
		director::ensure_schema(raw);
	});
	const federation::TaskStore tasks(db.files.open());
	for (const auto& workflow : loops::workflows()) {
		if (!workflow.loops) LAPILLI_CHECK(count(workflow.id).has_value());	//持ち主の作る表の列と食い違わない
	}

	const auto task = [&](const std::string& id, const std::string& state, const std::string& stage, std::int64_t at) {
		db.run("INSERT INTO federation_tasks (task_id, state, created_at, updated_at, task_json) VALUES (?,?,?,?,?)", {id, state, at, at, Json{{"stage", stage}}.dump()});
	};
	task("1", "queued", "review", kNoon);
	task("2", "leased", "review", kNoon);
	task("3", "leased", "work", kNoon);
	task("4", "done", "work", kNoon - kDay);
	task("5", "done", "work", kNoon - 31 * kDay);	//30 日より前に終わった物は数えない
	task("6", "needs-human", "work", kNoon - 40 * kDay);	//待っている物は、古くても数える
	task("7", "failed", "work", kNoon - 40 * kDay);
	const loops::Counts ledger{{1, 1, 1, 1}, {{"人へ回した", 1}}};
	LAPILLI_CHECK(count(loops::id::kTask) == ledger);

	db.run("INSERT INTO knowledge_flow_articles (id, url, state) VALUES (1,'a','open'),(2,'b','open'),(3,'c','open'),(4,'d','open'),(5,'e','review'),(6,'f','done')");
	db.run("INSERT INTO knowledge_flow_jobs (article_id, request_id, attempts, generation) VALUES (1,'1',0,0),(2,'2',0,1),(3,'3',0,0),(4,'4',4,0)");
	db.run("INSERT INTO knowledge_flow_stages VALUES (2,1,'fetch','{}',0),(2,1,'research-0','{}',0),(3,0,'fetch','{}',0),(3,0,'research-0','{}',0),(3,0,'research-1','{}',0)");
	const loops::Counts articles{{1, 1, 1, 1, 1}, {{"保留", 1}}};
	LAPILLI_CHECK(count(loops::id::kKnowledge) == articles);

	db.run("INSERT INTO director_steps (id, case_id, sequence, kind, title, status, created_at, updated_at) VALUES ('1','x',1,'k','t','completed',0,?),('2','x',2,'k','t','blocked',0,?),"
		   "('3','y',1,'k','t','pending',0,?),('4','z',1,'k','t','completed',0,?)", {kNoon, kNoon, kNoon, kNoon});
	const loops::Counts cases{{1, 0, 1, 1}, {}};
	LAPILLI_CHECK(count(loops::id::kDirector) == cases);
}
