// Domain: event-feed
// 出来事の台帳と口 (spec/feature/event-feed.md)。
//   元の台帳の増えた分だけを 1 度ずつ写すこと、起動の前からあった物を出来事にしないこと、見せる範囲が元の口と同じこと、
//   前に読んだ所から続けられること、カードの文を残さないこと、消す時刻と件数の上限を確かめる。
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "event_feed/ledger.hpp"
#include "http/event_feed_routes.hpp"
#include "interfaces/catalog.hpp"
#include "loops/step_store.hpp"
#include "loops_support.hpp"
#include "nexus/hook_log.hpp"
#include "nexus_inbound_support.hpp"
#include "pr/records.hpp"
#include "session_runs/ledger.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <set>

using namespace concordia;
using namespace concordia::test;
using event_feed::Origin;

namespace {

const std::set<Origin> kAll = {Origin::nexus, Origin::cloud, Origin::github, Origin::revisor, Origin::excubitor, Origin::hub, Origin::cards, Origin::loops, Origin::hooks};

struct Feed {
	Ledgers db;
	std::int64_t now = kNoon;
	event_feed::Ledger::Options options;
	std::unique_ptr<event_feed::Ledger> ledger;
	http::EventFeedRouteDeps deps;

	explicit Feed(event_feed::Ledger::Options wanted = {}) : options(wanted) {
		db.create([](auto& raw) {
			control_cards::ensure_schema(raw);
			loops::ensure_schema(raw);
			session_runs::ensure_schema(raw);
			pr::ensure_pr_schema(raw);
		});
		(void)nexus::HookLogStore(db.files.open(), 30);
		open();
	}
	void open() {
		ledger.reset();
		ledger = std::make_unique<event_feed::Ledger>(db.files.open(), options, now);
		deps = {.ledger = ledger.get(), .running = kAll, .owners = {{"site-a", "user-a"}, {"site-b", "user-b"}}, .failing = {}, .loops = {}, .keep_days = options.keep_days, .now_ms = [this] { return now; }};
	}
	void follow() const {
		for (const auto& follower : event_feed::Ledger::followers()) ledger->follow(follower, now);
	}
	[[nodiscard]] Answer get(const std::string& query = "", const http::RequestContext& who = InboundSites::admin()) const { return answer_of(http::handle_event_feed(deps, InboundSites::request("GET", "/v1/event-feed" + query), who)); }
	[[nodiscard]] Json events(const http::RequestContext& who = InboundSites::admin(), const std::string& query = "") const { return get(query, who).body.at("events"); }
	//新しい順の種類
	[[nodiscard]] std::vector<std::string> kinds(const http::RequestContext& who = InboundSites::admin()) const {
		std::vector<std::string> out;
		for (const auto& event : events(who)) out.push_back(event.at("kind"));
		return out;
	}
	control_cards::ControlCardRepository cards() const { return control_cards::ControlCardRepository(db.files.open()); }
	void hook(const std::string& site, const std::string& id, const std::string& decision, std::int64_t at = 0) {
		db.run("INSERT INTO nexus_hook_events (site_id, event_id, run_id, hook, event, decision, tool, reason_code, project_key, occurred_at, duration_ms, received_at) VALUES (?,?,'run-9','gate','gate',?,'Bash','no-force-push','cc',?,3,?)",
			{site, id, decision, at > 0 ? at : now, now});
	}
	void cloud(const std::string& id, const std::string& kind) {
		db.run("INSERT OR IGNORE INTO session_run_requests (request_id, idempotency_key, attempt_id, epoch, request_hash, workflow_id, workflow_version, service, operation, profile, target, kind, input, state, key_state, launch_by, report_sequence, "
			   "cancel_requested, restored, created_at, updated_at) VALUES (?,?,?,'e','h','review','1','cc','think','p','t','k','秘密の入力','x','x',0,0,0,0,?,?)",
			{id, "i" + id, "a" + id, now, now});
		db.run("INSERT INTO session_run_events (request_id, at, kind, detail) VALUES (?,?,?,'秘密の詳細')", {id, now, kind});
	}
	void step(const std::string& run, int turn, const Json& from, const std::string& to, const std::string& reason, std::int64_t at) {
		db.run("INSERT INTO loop_steps (workflow, run_key, turn, project, lap, from_step, to_step, reason, at) VALUES ('revisor-pr',?,?,'Cc',1,?,?,?,?)", {run, turn, from, to, reason, at});
	}
	std::string everything() {
		std::string out;
		for (const char* table : {"event_feed", "event_feed_marks"}) {
			for (const auto& row : db.read([&](org::Tx& tx) { return tx.query(std::string("SELECT * FROM ") + table); })) out += row.dump() + "\n";
		}
		return out;
	}
};

control_cards::CardSourceItem card(const std::string& key, const std::string& summary, std::int64_t at, std::optional<std::string> owner = std::nullopt) {
	control_cards::CardSourceItem out;
	out.source_kind = "hub:actio";
	out.source_key = key;
	out.card_kind = control_cards::CardKind::human_judgment;
	out.summary = summary;
	out.project = "Cc";
	out.raised_at = at;
	out.owner_user_id = std::move(owner);
	return out;
}

nexus::Observation run(const std::string& id, const std::string& state) {
	nexus::Observation out;
	out.native_session_id = id;
	out.provider = "claude";
	out.environment = "pc";
	out.state = state;
	out.project_key = "cc";
	return out;
}
nexus::ObservationReport report(std::int64_t at, std::vector<nexus::Observation> runs, bool complete = true) {
	nexus::ObservationReport out{.snapshot_id = "s", .complete = complete, .observed_at = shared::format_iso_ms(at), .observations = std::move(runs)};
	for (auto& each : out.observations) each.observed_at = out.observed_at;
	return out;
}

//個人の画面か鍵から来た要求
http::RequestContext screen(const std::string& user, std::vector<std::string> grants) {
	http::RequestContext context;
	context.public_side = true;
	context.client = "front_1";
	context.client_grants = std::move(grants);
	context.viewer.user_id = user;
	return context;
}
http::RequestContext outsider(const std::string& user) {
	http::RequestContext context;
	context.public_side = true;
	context.viewer.user_id = user;
	return context;
}
std::string state_of(const Json& body, const std::string& origin) {
	for (const auto& source : body.at("sources")) {
		if (source.at("origin") == origin) return source.at("state");
	}
	return "missing";
}

using Kinds = std::vector<std::string>;

} // namespace

LAPILLI_TEST("カード: 上がった・閉じた・開き直した・破棄したを 1 度ずつ残し、起動の前から開いていた物は出さない") {
	Feed f;
	auto cards = f.cards();
	cards.open("old", card("old", "前からある", f.now - kDay), f.now - kDay);
	f.now += kMinute;
	f.open();
	f.follow();
	LAPILLI_CHECK(f.events().empty());

	f.now += kMinute;
	cards.open("c1", card("c1", "秘密の判断", f.now), f.now);
	f.follow();
	f.follow();
	LAPILLI_CHECK_EQ(f.kinds(), Kinds{"card.raised"});
	const auto first = f.events().at(0);
	LAPILLI_CHECK_EQ(first.at("title"), "秘密の判断");
	LAPILLI_CHECK_EQ(first.at("subject"), "c1");
	LAPILLI_CHECK_EQ(first.at("project"), "Cc");
	LAPILLI_CHECK_EQ(first.at("at"), f.now);
	LAPILLI_CHECK_EQ(first.at("exact"), true);
	LAPILLI_CHECK_EQ(first.at("detail").at("cardKind"), "human_judgment");

	f.now += kMinute;
	cards.close("c1", "source_resolved", f.now);
	cards.close("old", "古い。文で書いた理由", f.now);
	f.follow();
	f.now += kMinute;
	cards.open("c1", card("c1", "秘密の判断", f.now), f.now);	//開き直し
	f.follow();
	f.follow();
	LAPILLI_CHECK_EQ(f.kinds(), (Kinds{"card.raised", "card.closed", "card.closed", "card.raised"}));
	LAPILLI_CHECK_EQ(f.events().at(0).at("detail").at("reopened"), true);
	//閉じた後に表示だけ変わっても、もう 1 度は出さない
	f.now += kMinute;
	f.db.run("UPDATE control_cards SET updated_at=? WHERE id='old'", {f.now});
	f.follow();
	LAPILLI_CHECK_EQ(f.kinds().size(), 4u);

	f.now += kMinute;
	f.db.run("UPDATE control_cards SET state='discarded', discarded_at=?, discard_reason='session_inactive', updated_at=? WHERE id='c1'", {f.now, f.now});
	f.follow();
	const auto gone = f.events().at(0);
	LAPILLI_CHECK_EQ(gone.at("detail").at("discarded"), true);
	LAPILLI_CHECK_EQ(gone.at("detail").at("reason"), "session_inactive");
	for (const auto& event : f.events()) LAPILLI_CHECK(event.at("subject") != "old" || !event.at("detail").contains("reason"));	//決まった語でない理由は残さない
	LAPILLI_CHECK(f.everything().find("秘密") == std::string::npos);	//カードの文は、この表に残らない
	LAPILLI_CHECK(f.everything().find("文で書いた") == std::string::npos);
}

LAPILLI_TEST("カード: 見て回る間に開いて閉じた物は、閉じた事が残る") {
	Feed f;
	f.follow();
	f.now += kMinute;
	auto cards = f.cards();
	cards.open("quick", card("quick", "すぐ済んだ", f.now), f.now);
	cards.close("quick", "done", f.now + 1000);
	f.now += 10'000;
	f.follow();
	f.follow();
	LAPILLI_CHECK_EQ(f.kinds(), Kinds{"card.closed"});
}

LAPILLI_TEST("カードは、いまの持ち主と管理者だけに見える。持ち主の無い物は全員") {
	Feed f;
	f.follow();
	f.now += kMinute;
	auto cards = f.cards();
	cards.open("open", card("open", "みんなの物", f.now), f.now);
	cards.open("mine", card("mine", "user-a の物", f.now, "user-a"), f.now);
	f.follow();
	LAPILLI_CHECK_EQ(f.events().size(), 2u);
	LAPILLI_CHECK_EQ(f.events(outsider("user-a")).size(), 2u);
	LAPILLI_CHECK_EQ(f.events(outsider("user-b")).size(), 1u);
	LAPILLI_CHECK_EQ(f.events(screen("user-b", {"cards:read"})).size(), 1u);
	LAPILLI_CHECK_EQ(f.events({}).size(), 1u);	//名乗っていない手元の画面
	f.db.run("UPDATE control_cards SET owner_user_id='user-b' WHERE id='mine'");
	LAPILLI_CHECK_EQ(f.events(outsider("user-a")).size(), 1u);
	LAPILLI_CHECK_EQ(f.events(outsider("user-b")).size(), 2u);
}

LAPILLI_TEST("ループ: 段が動いた時だけ。初めて見た段は出さず、遅れて入った分も 1 度だけ") {
	Feed f;
	f.step("pr-1", 1, nullptr, "review", "first_seen", f.now - kHour);
	f.step("pr-1", 2, "review", "fix", "advanced", f.now - kMinute);	//台帳を作る前
	f.follow();
	LAPILLI_CHECK(f.events().empty());
	f.now += kHour;
	f.step("pr-1", 3, "fix", "review", "went_back", f.now - kMinute);
	f.follow();
	f.step("pr-1", 4, "review", "merge", "advanced", f.now - 2 * kMinute);	//後から、前の時刻で
	f.step("pr-2", 1, nullptr, "review", "first_seen", f.now);
	f.follow();
	f.follow();
	LAPILLI_CHECK_EQ(f.kinds(), (Kinds{"loop.moved", "loop.moved"}));
	const auto moved = f.events().at(0);
	LAPILLI_CHECK_EQ(moved.at("subject"), "pr-1");
	LAPILLI_CHECK_EQ(moved.at("detail").at("workflow"), "revisor-pr");
	LAPILLI_CHECK(moved.at("detail").at("workflowTitle").is_string());
	LAPILLI_CHECK_EQ(moved.at("detail").at("from").at("code"), "fix");
	LAPILLI_CHECK_EQ(moved.at("detail").at("to").at("code"), "review");
	LAPILLI_CHECK_EQ(moved.at("detail").at("reason"), "went_back");
	LAPILLI_CHECK(moved.at("title").is_null());	//もう一覧に無い物の名前は引けない
	f.deps.loops = [] {
		loops::Snapshot out;
		out["revisor-pr"].items.emplace_back().item = item("pr-1", "review");
		return out;
	};
	LAPILLI_CHECK_EQ(f.events().at(0).at("title"), "題 pr-1");
	//1 件ずつを見られない人には出ない
	LAPILLI_CHECK(f.events(outsider("user-a")).empty());
	LAPILLI_CHECK_EQ(f.events(screen("user-a", {"loops:read"})).size(), 2u);
}

LAPILLI_TEST("AI の制止: 止めた・注意だけを残し、許した物は残さない。自分の拠点の分だけ見える") {
	Feed f;
	f.now += 1000;
	f.hook("site-a", "1", "allow");
	f.hook("site-a", "2", "deny");
	f.hook("site-b", "3", "warn");
	f.follow();
	f.follow();
	LAPILLI_CHECK_EQ(f.kinds(), (Kinds{"guard.warned", "guard.denied"}));
	const auto denied = f.events(outsider("user-a"));
	LAPILLI_CHECK_EQ(denied.size(), 1u);
	LAPILLI_CHECK_EQ(denied.at(0).at("site"), "site-a");
	LAPILLI_CHECK_EQ(denied.at(0).at("detail"), (Json{{"hook", "gate"}, {"event", "gate"}, {"tool", "Bash"}, {"rule", "no-force-push"}}));
	LAPILLI_CHECK(f.events(outsider("user-c")).empty());
	LAPILLI_CHECK_EQ(state_of(f.get("", outsider("user-c")).body, "hooks"), "not_yours");
	LAPILLI_CHECK_EQ(f.events(screen("user-b", {"hooks:read"})).size(), 1u);
}

LAPILLI_TEST("クラウドの走行: 始まった物の始まりと終わりだけ。始まる前の取り消しは出さず、入力と答えは残さない") {
	Feed f;
	f.cloud("before", "claimed");
	f.now += kMinute;
	f.follow();
	f.cloud("a", "accepted");
	f.cloud("a", "claimed");
	f.cloud("b", "cancelled");
	f.cloud("c", "claimed");
	f.follow();
	f.now += kMinute;
	f.cloud("a", "succeeded");
	f.cloud("c", "unknown");
	f.follow();
	f.follow();
	LAPILLI_CHECK_EQ(f.kinds(), (Kinds{"session.lost", "session.ended", "session.started", "session.started", "session.started"}));
	const auto ended = f.events().at(1);
	LAPILLI_CHECK_EQ(ended.at("subject"), "a");
	LAPILLI_CHECK_EQ(ended.at("detail"), (Json{{"workflow", "review"}, {"service", "cc"}, {"operation", "think"}, {"result", "succeeded"}}));
	LAPILLI_CHECK(f.everything().find("秘密") == std::string::npos);
	LAPILLI_CHECK(f.events(outsider("user-a")).empty());
}

LAPILLI_TEST("PR のマージ: GitHub と Revisor。前からマージ済みの物は出さず、鍵に見える題は出さない") {
	Feed f;
	const auto github = [&](int number, const std::string& title, std::int64_t merged_ms) {
		f.db.run("INSERT INTO pr_records (repo_origin, number, title, base_branch, state, created_at, updated_at, merged_at) VALUES ('LUDIARS/Concordia',?,?,'main','merged',1,?,?)", {number, title, merged_ms / 1000, merged_ms / 1000});
	};
	const auto review = [&](const std::string& id, const std::string& status, std::int64_t created) {
		pr::LocalPr out;
		out.id = id;
		out.number = 12;
		out.repository = "LUDIARS/Concordia";
		out.title = "口を足す";
		out.base_ref = "main";
		out.status = status;
		out.created_at = shared::format_iso_ms(created);
		out.updated_at = shared::format_iso_ms(f.now);
		return out;
	};
	github(1, "前の物", f.now - kDay);
	f.follow();
	f.ledger->observe_reviews({review("old", "merged", f.now - kDay), review("r1", "open", f.now - kDay)}, f.now);
	LAPILLI_CHECK(f.events().empty());
	f.now += kHour;
	github(2, "台帳を足す", f.now - kMinute);
	github(3, "鍵 ghp_" + std::string(18, 'a') + std::string(18, '7'), f.now);
	f.follow();
	f.follow();
	const auto merged = f.events();
	LAPILLI_CHECK_EQ(merged.size(), 2u);
	LAPILLI_CHECK(merged.at(0).at("title").is_null());
	LAPILLI_CHECK_EQ(merged.at(1).at("title"), "台帳を足す");
	LAPILLI_CHECK_EQ(merged.at(1).at("project"), "Concordia");
	LAPILLI_CHECK_EQ(merged.at(1).at("detail"), (Json{{"repository", "LUDIARS/Concordia"}, {"number", 2}, {"base", "main"}}));
	//Revisor: 開いていた物がマージされた・見ないうちに出てマージされた
	const std::vector<pr::LocalPr> now_merged{review("old", "merged", kNoon - kDay), review("r1", "merged", kNoon - kDay), review("r2", "merged", kNoon + kMinute), review("r3", "closed", kNoon + kMinute)};
	f.ledger->observe_reviews(now_merged, f.now);
	f.ledger->observe_reviews(now_merged, f.now + kMinute);
	std::set<std::string> ids;
	for (const auto& event : f.events()) {
		if (event.at("origin") == "revisor") ids.insert(event.at("subject"));
	}
	LAPILLI_CHECK_EQ(ids, (std::set<std::string>{"r1", "r2"}));
	LAPILLI_CHECK_EQ(f.events(outsider("user-c")).size(), 4u);	//PR は入れた人の全員 (元の口と同じ)
}

LAPILLI_TEST("走行: 拠点の最初の報告は様子だけを覚え、次からの始まりと終わりを残す") {
	Feed f;
	f.ledger->observe_sessions("site-a", report(f.now, {run("r1", "active"), run("r0", "ended")}), {}, f.now);
	LAPILLI_CHECK(f.events().empty());
	f.now += kMinute;
	f.ledger->observe_sessions("site-a", report(f.now - 1000, {run("r1", "waiting"), run("r2", "active"), run("r9", "ended")}), {}, f.now);
	LAPILLI_CHECK_EQ(f.kinds(), Kinds{"session.started"});	//初めから終わっていた r9 は出さない
	const auto started = f.events().at(0);
	LAPILLI_CHECK_EQ(started.at("subject"), "r2");
	LAPILLI_CHECK_EQ(started.at("site"), "site-a");
	LAPILLI_CHECK_EQ(started.at("project"), "cc");
	LAPILLI_CHECK_EQ(started.at("at"), f.now - 1000);
	LAPILLI_CHECK_EQ(started.at("exact"), false);
	LAPILLI_CHECK_EQ(started.at("detail"), (Json{{"provider", "claude"}, {"environment", "pc"}}));
	f.now += kMinute;
	//全部の一覧でなければ、無い物を終わったとは言わない。古い報告は見ない
	f.ledger->observe_sessions("site-a", report(f.now, {run("r2", "ended")}, false), {"r2"}, f.now);
	LAPILLI_CHECK_EQ(f.events().size(), 1u);
	f.ledger->observe_sessions("site-a", report(f.now, {run("r2", "ended"), run("r3", "unknown")}), {}, f.now);
	LAPILLI_CHECK_EQ(f.events().size(), 3u);	//r2 は終わり、r1 は一覧から消えた
	std::map<std::string, std::string> results;
	for (const auto& event : f.events()) {
		if (event.at("kind") == "session.ended") results[event.at("subject")] = event.at("detail").at("result");
	}
	LAPILLI_CHECK_EQ(results, (std::map<std::string, std::string>{{"r1", "gone"}, {"r2", "ended"}}));
	f.now += kMinute;
	f.ledger->observe_sessions("site-a", report(f.now, {run("r2", "active")}), {}, f.now);
	LAPILLI_CHECK_EQ(f.events().at(0).at("detail").at("resumed"), true);
	//ほかの拠点は別。持ち主だけに見える
	f.ledger->observe_sessions("site-b", report(f.now, {run("r1", "active")}), {}, f.now);
	LAPILLI_CHECK_EQ(f.events(outsider("user-a")).size(), 4u);
	LAPILLI_CHECK(f.events(outsider("user-b")).empty());
	LAPILLI_CHECK(f.events(screen("user-b", {"sessions:read"})).empty());
	f.ledger->forget_site("site-a");
	LAPILLI_CHECK(f.events().empty());
	LAPILLI_CHECK(f.everything().find("site-a") == std::string::npos);
}

LAPILLI_TEST("サービス: 様子が変わった時だけ。分からない間は前のまま、ほかが見ている物は二重に出さない") {
	Feed f;
	const auto look = [&](Origin by, std::optional<bool> up, bool quiet = false) { f.ledger->observe_services(by, {{.site = by == Origin::hub ? "" : "host", .code = "actio", .name = "Actio", .up = up, .at = f.now, .quiet = quiet}}, f.now += kMinute); };
	look(Origin::excubitor, std::nullopt);
	look(Origin::excubitor, true);
	look(Origin::excubitor, true);
	LAPILLI_CHECK(f.events().empty());
	look(Origin::excubitor, false);
	look(Origin::excubitor, std::nullopt);
	look(Origin::excubitor, false);
	look(Origin::excubitor, true);
	LAPILLI_CHECK_EQ(f.kinds(), (Kinds{"service.recovered", "service.stopped"}));
	LAPILLI_CHECK_EQ(f.events().at(1).at("title"), "Actio");
	LAPILLI_CHECK_EQ(f.events().at(1).at("site"), "host");
	look(Origin::hub, true);
	look(Origin::hub, false, true);
	look(Origin::hub, true, true);
	LAPILLI_CHECK_EQ(f.events().size(), 2u);
	look(Origin::hub, false);
	LAPILLI_CHECK_EQ(f.events().at(0).at("kind"), "service.unreachable");
	LAPILLI_CHECK(f.events().at(0).at("site").is_null());
	LAPILLI_CHECK_EQ(f.kinds(outsider("user-c")), Kinds{"service.unreachable"});	//稼働の表は管理者だけ、Hub は全員
}

LAPILLI_TEST("再起動しても、動いていた物を始まりや復帰として出し直さず、止まっていた間の変化は出す") {
	Feed f;
	auto cards = f.cards();
	f.follow();
	f.ledger->observe_sessions("site-a", report(f.now, {run("r1", "active"), run("r2", "active")}), {}, f.now);
	f.ledger->observe_services(Origin::hub, {{.site = "", .code = "actio", .name = "Actio", .up = true, .at = f.now}}, f.now);
	const auto before = f.get().body.at("cursor").get<std::string>();
	f.now += kHour;
	cards.open("c1", card("c1", "止まっている間", f.now), f.now);
	f.now += kHour;
	f.open();
	f.follow();
	f.ledger->observe_sessions("site-a", report(f.now, {run("r1", "active")}), {}, f.now);
	f.ledger->observe_services(Origin::hub, {{.site = "", .code = "actio", .name = "Actio", .up = true, .at = f.now}}, f.now);
	LAPILLI_CHECK_EQ(f.kinds(), (Kinds{"session.ended", "card.raised"}));
	const auto next = f.get("?after=" + before).body;	//前の印は、再起動の後も続く
	LAPILLI_CHECK_EQ(next.at("continued"), true);
	LAPILLI_CHECK_EQ(next.at("events").size(), 2u);
}

LAPILLI_TEST("続きから読む: 印の後の分だけが、もれずに 1 度ずつ返る") {
	Feed f;
	f.follow();
	for (int i = 0; i < 7; ++i) f.hook("site-a", std::to_string(i), "deny", f.now + i);
	f.now += 100;
	f.follow();
	const auto latest = f.get("?limit=3").body;
	LAPILLI_CHECK_EQ(latest.at("events").size(), 3u);
	LAPILLI_CHECK_EQ(latest.at("events").at(0).at("at"), kNoon + 6);	//新しい順
	LAPILLI_CHECK_EQ(latest.at("more"), false);
	const auto cursor = latest.at("cursor").get<std::string>();
	const auto idle = f.get("?after=" + cursor).body;
	LAPILLI_CHECK(idle.at("events").empty());
	LAPILLI_CHECK_EQ(idle.at("cursor"), cursor);
	for (int i = 7; i < 12; ++i) f.hook("site-a", std::to_string(i), "deny", f.now);
	f.hook("site-b", "theirs", "deny", f.now);
	f.follow();
	std::set<std::string> seen;
	auto at = cursor;
	for (int page = 0; page < 3; ++page) {
		const auto body = f.get("?limit=2&after=" + at, outsider("user-a")).body;
		for (const auto& event : body.at("events")) LAPILLI_CHECK(seen.insert(event.at("id")).second);
		LAPILLI_CHECK_EQ(body.at("more"), page < 2);
		LAPILLI_CHECK_EQ(body.at("continued"), true);
		at = body.at("cursor");
	}
	LAPILLI_CHECK_EQ(seen.size(), 5u);
	//人の分が増えても、自分の印は動かない (何か起きた事も分からない)
	f.hook("site-b", "theirs-2", "deny", f.now);
	f.follow();
	LAPILLI_CHECK_EQ(f.get("?after=" + at, outsider("user-a")).body.at("cursor"), at);
}

LAPILLI_TEST("合わない印は、続きのふりをせず、最近の分を返す") {
	Feed f;
	f.follow();
	f.hook("site-a", "1", "deny");
	f.follow();
	for (const auto* after : {"5-1", "0-0"}) {
		const auto body = f.get(std::string("?after=") + after).body;
		LAPILLI_CHECK_EQ(body.at("continued"), false);
		LAPILLI_CHECK_EQ(body.at("events").size(), 1u);
	}
	LAPILLI_CHECK_EQ(f.get("?after=" + std::to_string(kNoon) + "-999").body.at("continued"), false);
	for (const auto* bad : {"?after=", "?after=abc", "?after=1", "?after=1-2-3", "?after=-1--2", "?after=1-99999999999999999999"}) LAPILLI_CHECK_EQ(f.get(bad).error(), "invalid_after");
	for (const auto* bad : {"?limit=0", "?limit=201", "?limit=x", "?limit=5x", "?limit=-1"}) LAPILLI_CHECK_EQ(f.get(bad).error(), "invalid_limit");
}

LAPILLI_TEST("保存期間を過ぎた物は見せずに消し、読み残しのある印には続かないと答える") {
	Feed f({.keep_days = 10, .hook_keep_days = 3});
	f.follow();
	f.hook("site-a", "1", "deny");
	auto cards = f.cards();
	cards.open("c1", card("c1", "題", f.now), f.now);
	f.follow();
	const auto start = std::to_string(kNoon) + "-0";
	f.now += 4 * kDay;
	LAPILLI_CHECK_EQ(f.kinds(), Kinds{"card.raised"});	//フックは、元の記録の期間に合わせる
	LAPILLI_CHECK_EQ(f.ledger->sweep(f.now), 1);
	LAPILLI_CHECK_EQ(f.ledger->sweep(f.now), 0);
	f.now += 7 * kDay;
	LAPILLI_CHECK(f.events().empty());
	LAPILLI_CHECK_EQ(f.ledger->sweep(f.now), 1);
	LAPILLI_CHECK_EQ(f.get("?after=" + start).body.at("continued"), false);
	//消した物を、元の台帳からまた写さない
	f.follow();
	LAPILLI_CHECK(f.events().empty());
	const auto cursor = f.get().body.at("cursor").get<std::string>();
	LAPILLI_CHECK_EQ(f.get("?after=" + cursor).body.at("continued"), true);
}

LAPILLI_TEST("件数の上限を超えたら古い方から消し、元の台帳に残っていても写し直さない") {
	Feed f({.max_rows = 5});
	f.follow();
	for (int i = 1; i <= 8; ++i) f.step("pr-1", i + 1, "fix", "review", "advanced", f.now + i * 1000);
	f.now += kHour;
	f.follow();
	LAPILLI_CHECK_EQ(f.events().size(), 8u);
	LAPILLI_CHECK_EQ(f.ledger->sweep(f.now), 3);
	f.follow();
	LAPILLI_CHECK_EQ(f.events().size(), 5u);
	LAPILLI_CHECK_EQ(f.events().at(4).at("at"), kNoon + 4000);
}

LAPILLI_TEST("個人の画面と鍵には、元の口の許可がある物だけ。足りない許可は名前で分かる") {
	Feed f;
	f.follow();
	f.now += kMinute;
	f.hook("site-a", "1", "deny");
	f.step("pr-1", 2, "fix", "review", "advanced", f.now);
	auto cards = f.cards();
	cards.open("c1", card("c1", "題", f.now), f.now);
	f.follow();
	LAPILLI_CHECK_EQ(f.events(screen("user-a", {"events:read"})).size(), 0u);
	LAPILLI_CHECK_EQ(f.kinds(screen("user-a", {"events:read", "cards:read"})), Kinds{"card.raised"});
	LAPILLI_CHECK_EQ(f.events(screen("user-a", {"*:read"})).size(), 3u);
	const auto body = f.get("", screen("user-a", {"events:read", "cards:read", "cards:write"})).body;
	LAPILLI_CHECK_EQ(state_of(body, "cards"), "on");
	LAPILLI_CHECK_EQ(state_of(body, "loops"), "not_granted");
	for (const auto& source : body.at("sources")) {
		LAPILLI_CHECK(source.at("grant").get<std::string>().ends_with(":read"));
		LAPILLI_CHECK(!source.at("kinds").empty());
	}
	LAPILLI_CHECK_EQ(body.at("sources").size(), event_feed::origin_rules().size());
	//操作の一覧にある許可だけを名乗る
	for (const auto& rule : event_feed::origin_rules()) {
		const bool real = std::ranges::any_of(interfaces::catalog(), [&](const auto& operation) { return operation.group + std::string(":read") == rule.grant; });
		LAPILLI_CHECK(real);
	}
	//記録していない物と、読めていない物
	f.deps.running = {Origin::cards, Origin::hooks};
	f.deps.failing = [] { return std::set<Origin>{Origin::cards, Origin::loops}; };
	const auto partial = f.get().body;
	LAPILLI_CHECK_EQ(state_of(partial, "cards"), "unreadable");
	LAPILLI_CHECK_EQ(state_of(partial, "loops"), "off");
	LAPILLI_CHECK_EQ(partial.at("events").size(), 2u);	//読めていなくても、残っている分は見せる
}

LAPILLI_TEST("口: 読むだけ。旗が切なら 503、写しは残させない") {
	Feed f;
	LAPILLI_CHECK(!http::handle_event_feed(f.deps, InboundSites::request("GET", "/v1/event-feeds"), {}));
	LAPILLI_CHECK_EQ(http::handle_event_feed(f.deps, InboundSites::request("POST", "/v1/event-feed"), InboundSites::admin())->status, 405);
	LAPILLI_CHECK_EQ(answer_of(http::handle_event_feed({}, InboundSites::request("GET", "/v1/event-feed"), InboundSites::admin())).error(), "event_feed_unavailable");
	const auto response = http::handle_event_feed(f.deps, InboundSites::request("GET", "/v1/event-feed"), InboundSites::admin());
	LAPILLI_CHECK_EQ(lapilli::http::header_value(response->headers, "cache-control").value_or(""), "private, no-store");
	LAPILLI_CHECK_EQ(Json::parse(response->body).at("keepDays"), 30);
}

LAPILLI_TEST("元の表が 1 つも無くても動き、ほかの接続が書いた時だけ、動いたと言う") {
	Ledgers db;
	event_feed::Ledger ledger(db.files.open(), {}, kNoon);
	for (const auto& follower : event_feed::Ledger::followers()) ledger.follow(follower, kNoon);
	LAPILLI_CHECK(ledger.moved());
	LAPILLI_CHECK(!ledger.moved());
	for (const auto& follower : event_feed::Ledger::followers()) ledger.follow(follower, kNoon);
	LAPILLI_CHECK(!ledger.moved());	//自分の書き込みは数えない
	db.run("CREATE TABLE other (x)");
	LAPILLI_CHECK(ledger.moved());
}
