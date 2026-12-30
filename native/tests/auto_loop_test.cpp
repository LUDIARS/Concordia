// Domain: auto-loop
// 各自の Nexus が回すオートループの状態 (計画の決定 87、spec/feature/auto-loop-cc.md)。
//   受ける形の検査・同じ作業を 2 台に渡さないこと・承認の確かめ直し・結果の分からない作業・見せ方・日報を、口から通して確かめる。
//   返事の読み方は C++ 版で作った物なので、手で書いた場合で見る。Discord へは繋がらない。
#include "app/auto_loop_runtime.hpp"
#include "auto_loop/answer.hpp"
#include "auto_loop/business_day.hpp"
#include "auto_loop/reporter.hpp"
#include "http/auto_loop_routes.hpp"
#include "nexus_inbound_support.hpp"

#include <lapilli/test/check.hpp>

#include <functional>
#include <set>

using namespace concordia;
using namespace concordia::test;
namespace loop = concordia::auto_loop;

namespace {

constexpr std::int64_t kStart = 1798167600000;	//2026-12-25 12:00 (日本時間)
constexpr std::int64_t kMinute = 60'000;
constexpr std::int64_t kHour = 60 * kMinute;

Json counts(const Json& some = Json::object()) {
	Json out{{"waiting", 0}, {"processing", 0}, {"humanReply", 0}, {"implementedReview", 0}, {"failed", 0}, {"timedOut", 0}};
	out.update(some);
	return out;
}
Json report(const Json& claims = Json::array(), const Json& more = Json::object()) {
	Json out{{"schemaVersion", 1}, {"switchedOn", true}, {"running", true}, {"stampede", false}, {"scope", "owner-personal-only"}, {"stopReasons", Json::array()}, {"projects", Json::array()},
		{"categories", Json::array()}, {"totals", counts()}, {"slots", Json{{"used", 0}, {"limit", 3}}}, {"tasksState", "ready"}, {"claims", claims}};
	out.update(more);
	return out;
}
Json stopped() { return report(Json::array(), Json{{"switchedOn", false}, {"running", false}, {"stopReasons", Json::array({"switched_off"})}}); }
Json claim_body(const std::string& id, const std::string& reference, const Json& more = Json::object()) {
	Json out{{"schemaVersion", 1}, {"claimId", id}, {"reference", "actio:" + reference}, {"code", "Cc"}, {"taskVersion", "v1"}, {"check", Json{{"rulesVersion", 1}, {"result", "clear"}}}};
	out.update(more);
	return out;
}

struct World {
	InboundSites net{kStart};
	loop::Store store{net.files.open(), org::Clock{[this] { return net.now; }, [] { return std::string("00000000-0000-4000-8000-000000000000"); }}};
	std::unique_ptr<nexus::AnswerRepository> answers;
	http::AutoLoopRouteDeps deps;
	int serial = 0;
	std::set<std::string> unapproved;	//持ち主が設定を認めていない拠点

	World() {
		auto db = net.files.open();
		nexus::ensure_answer_schema(db);
		answers = std::make_unique<nexus::AnswerRepository>(std::move(db));
		deps.sites = &net.sites;
		deps.answers = answers.get();
		deps.settings_approved = [this](const std::string& site) { return !unapproved.contains(site); };
		deps.view = {&store, true, net.owners, [this] {
						 std::vector<nexus::MachineSite> out;
						 for (const auto& site : net.sites.list()) out.push_back({site.site_id, site.name, site.last_seen_at, false});
						 return out;
					 }, [] { return std::vector<loop::ProjectName>{{"Cc", "Concordia"}, {"Ai", "Amicii"}}; }, [this] { return net.now; }};
	}
	Answer post(const std::string& site, const std::string& path, const Json& body) { return answer_of(http::handle_auto_loop(deps, net.signed_request(site, "POST", path, body.dump()), {})); }
	Answer status(const std::string& site, const Json& body) { return post(site, "/v1/nexus/loop", body); }
	Answer claim(const std::string& site, const Json& body) { return post(site, "/v1/nexus/loop/claims", body); }
	Answer finish(const std::string& site, const std::string& id, const std::string& outcome) {
		return post(site, "/v1/nexus/loop/results", Json{{"schemaVersion", 1}, {"results", Json::array({Json{{"claimId", id}, {"outcome", outcome}}})}});
	}
	Answer get(const std::string& path, const http::RequestContext& who) { return answer_of(http::handle_auto_loop(deps, InboundSites::request("GET", path), who)); }
	Json admin_view() { return get("/v1/admin/auto-loop", InboundSites::admin()).body; }
	Answer release(const std::string& site, const std::string& id, const http::RequestContext& who = InboundSites::admin()) {
		return answer_of(http::handle_auto_loop(deps, InboundSites::request("POST", "/v1/admin/auto-loop/claims/release", Json{{"site_id", site}, {"claim_id", id}}.dump()), who));
	}
	void answer_card(const std::string& site, const std::string& card, const std::string& text) {
		answers->put("cc-" + card, site, card, text, net.owners.at(site), net.now, [this] { return "answer-" + std::to_string(++serial); });
	}
	//取れたら空、取れなければ理由
	std::string refusal(const std::string& site, const Json& body) {
		const auto got = claim(site, body);
		LAPILLI_CHECK_EQ(got.status, 200);
		return got.body.at("granted").get<bool>() ? "" : got.body.at("reason").get<std::string>();
	}
};

} // namespace

LAPILLI_TEST("業務日は日本時間の 4:00 で変わる") {
	LAPILLI_CHECK_EQ(loop::business_date(1798138799999), std::string("2026-12-24"));
	LAPILLI_CHECK_EQ(loop::business_date(1798138800000), std::string("2026-12-25"));
}

LAPILLI_TEST("迷う返事は承認にしない") {
	using loop::Decision;
	for (const auto* text : {"承認", "承認。", " 承認します ", "ＯＫ", "はい", "進めてください", "承認: 本番の DB には触らない", "承認（テスト環境だけ）", "承認します。マージは後で行うこと", "OK\nログも残して", "条件付き承認: 火曜より前に終える", "承認: 列 A だけ。列 B は消さない", "OK, notify the team first"}) {
		LAPILLI_CHECK(loop::read_answer(text) == Decision::Approve);
	}
	for (const auto* text : {"断る", "却下", "見送り", "承認しない", "許可しません", "だめ。", "いいえ、まだ早い", "見送り: 来月に回す", "no"}) LAPILLI_CHECK(loop::read_answer(text) == Decision::Decline);
	for (const auto* text : {"", "うーん", "承認しようか迷う", "承認かな", "承認？", "承認: でも", "承認、しない", "はい、やっぱり保留で", "たぶん大丈夫", "テスト環境だけでやって", "条件付き", "条件付き承認:", "却下ではなく承認", "はい、断ります", "はい、やめてください", "はい、だめです", "はい、いいえ", "承認、中止で", "承認 しないで", "承認、しないでください", "承認 (しない)", "承認: 断る", "OK, reject", "yes, but do not proceed", "yes, don't", "却下、いや承認", "これは承認が必要ですか", "no problem", "承認待ち"}) {
		LAPILLI_CHECK(loop::read_answer(text) == Decision::Unclear);
	}
}

LAPILLI_TEST("名乗らない要求・旗が切・形の違う本文は受けない") {
	World w;
	LAPILLI_CHECK_EQ(answer_of(http::handle_auto_loop(w.deps, InboundSites::request("POST", "/v1/nexus/loop", report().dump()), {})).status, 401);
	const auto refused = [&](const std::string& path, const Json& body, const std::string& where) {
		const auto got = w.post("site-a", path, body);
		LAPILLI_CHECK_EQ(got.status, 400);
		LAPILLI_CHECK(got.detail().starts_with(where));
	};
	refused("/v1/nexus/loop", report(Json::array(), Json{{"title", "題"}}), "body.title: unknown key");
	refused("/v1/nexus/loop", report(Json::array(), Json{{"switchedOn", false}}), "body.running");
	refused("/v1/nexus/loop", report(Json::array(), Json{{"stopReasons", Json::array({"switched_off"})}}), "body.running");
	refused("/v1/nexus/loop", report(Json::array({"c-1", "c-1"})), "body.claims.1: duplicated");
	refused("/v1/nexus/loop", report(Json::array({1})), "body.claims.0: expected string");
	refused("/v1/nexus/loop", report(Json::array(), Json{{"projects", Json::array({Json{{"code", "Cc"}, {"enabled", true}, {"counts", Json{{"waiting", 1}}}}})}}), "body.projects[0].counts.processing: required");
	refused("/v1/nexus/loop", report(Json::array(), Json{{"slots", 3}}), "body.slots: expected object");
	refused("/v1/nexus/loop/claims", claim_body("c-1", ""), "body.reference");
	refused("/v1/nexus/loop/claims", claim_body("c-1", "a", Json{{"title", "題"}}), "body.title: unknown key");
	//点検していない Nexus には渡さない
	auto unchecked = claim_body("c-1", "a");
	unchecked.erase("check");
	refused("/v1/nexus/loop/claims", unchecked, "body.check: required");
	refused("/v1/nexus/loop/claims", claim_body("c-1", "a", Json{{"check", Json{{"rulesVersion", 0}, {"result", "clear"}}}}), "body.check.rulesVersion: too old");
	refused("/v1/nexus/loop/claims", claim_body("c-1", "a", Json{{"check", Json{{"rulesVersion", 1}, {"result", "unsure"}}}}), "body.check.result: unexpected value");
	refused("/v1/nexus/loop/claims", claim_body("c-1", "a", Json{{"check", Json{{"rulesVersion", 1}, {"result", "approved"}}}}), "body.check.cardId: required");
	refused("/v1/nexus/loop/claims", claim_body("c-1", "a", Json{{"check", Json{{"rulesVersion", 1}, {"result", "clear"}, {"cardId", "k"}}}}), "body.check.cardId: only with approved");
	refused("/v1/nexus/loop/results", Json{{"schemaVersion", 1}, {"results", Json::array({Json{{"claimId", "c-1"}, {"outcome", "done"}}})}}, "body.results[0].outcome: unexpected value");
	w.deps.view.enabled = false;
	for (const char* path : {"/v1/nexus/loop", "/v1/nexus/loop/claims", "/v1/nexus/loop/results"}) {
		const auto off = w.post("site-a", path, report());
		LAPILLI_CHECK_EQ(off.status, 503);
		LAPILLI_CHECK_EQ(off.error(), std::string("nexus_loop_disabled"));
	}
	LAPILLI_CHECK(w.store.sites().empty());
	LAPILLI_CHECK_EQ(w.admin_view().at("effective").at("reasons").at(0).at("code").get<std::string>(), std::string("disabled"));
	LAPILLI_CHECK_EQ(w.post("site-a", "/v1/nexus/loop/other", report()).status, 404);
	w.deps.view.enabled = true;
	w.deps.view.store = nullptr;
	LAPILLI_CHECK_EQ(w.status("site-a", report()).error(), std::string("nexus_loop_unavailable"));
}

LAPILLI_TEST("同じ作業は 1 台にしか渡さない。動いていると名乗っていない拠点には渡さない") {
	World w;
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t1")), std::string("loop_not_running"));
	w.status("site-a", stopped());
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t1")), std::string("loop_not_running"));
	w.status("site-a", report());
	w.status("site-b", report());
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t1")), std::string());
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-1", "t1")), std::string("held"));
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-2", "t1")), std::string("held"));
	//応答を受け取れずに送り直した届け出は、同じ答え
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t1")), std::string());
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t2")), std::string("claim_id_reused"));
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t1", Json{{"taskVersion", "v2"}})), std::string("claim_id_reused"));
	//別の拠点の届け出 ID は、別の物
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("a-1", "t2")), std::string());
	//15 分報告が無ければ、新しい作業は渡さない
	w.net.now += 15 * kMinute + 1;
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-3", "t3")), std::string("loop_not_running"));
}

LAPILLI_TEST("持ち主が設定を認めていない拠点には、ほかの条件がそろっても渡さない") {
	World w;
	w.status("site-a", report());
	w.unapproved.insert("site-a");
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t1")), std::string("settings_not_approved"));
	LAPILLI_CHECK(w.admin_view().at("claims").empty());
	w.unapproved.clear();
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t1")), std::string());
	//認めたかを確かめられないときも渡さない
	w.deps.settings_approved = nullptr;
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-2", "t2")), std::string("settings_not_approved"));
	w.status("site-a", report(Json::array(), Json{{"switchedOn", true}, {"running", false}, {"stopReasons", Json::array({"settings_not_approved"})}}));
	LAPILLI_CHECK(w.admin_view().at("sites").at(0).at("stopReasons").at(0).at("text").get<std::string>().find("まだ Cc で認めていません") != std::string::npos);
}

LAPILLI_TEST("終わった作業は、中身が変わるまで渡さない。失敗と返却は取り直せる") {
	World w;
	w.status("site-a", report());
	w.status("site-b", report());
	for (const auto* outcome : {"completed", "already_done"}) {
		const std::string task = outcome;
		LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-" + task, task)), std::string());
		const auto done = w.finish("site-a", "a-" + task, outcome);
		LAPILLI_CHECK(same(done.body, Json{{"ok", true}, {"recorded", 1}, {"notHeld", Json::array()}}, "finish"));
		LAPILLI_CHECK_EQ(w.finish("site-a", "a-" + task, outcome).body.at("recorded").get<int>(), 1);
		LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-" + task, task)), std::string("already_finished"));
		LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-" + task, task)), std::string("already_finished"));
		LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-" + task, task, Json{{"taskVersion", "v2"}})), std::string());
	}
	for (const auto* outcome : {"failed", "timed_out", "returned"}) {
		const std::string task = outcome;
		LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-" + task, task)), std::string());
		w.finish("site-a", "a-" + task, outcome);
		LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-" + task, task)), std::string());
	}
	//持っていない物・ほかの拠点の物・違う結果への書き換えは記録しない
	LAPILLI_CHECK(same(w.finish("site-a", "nothing", "completed").body.at("notHeld"), Json::array({"nothing"}), "nothing"));
	LAPILLI_CHECK(same(w.finish("site-a", "b-failed", "completed").body.at("notHeld"), Json::array({"b-failed"}), "other site"));
	w.finish("site-b", "b-failed", "completed");
	LAPILLI_CHECK(same(w.finish("site-b", "b-failed", "failed").body.at("notHeld"), Json::array({"b-failed"}), "changed"));
}

LAPILLI_TEST("人の承認は、Cc に残った返事を読み直して確かめ、1 度だけ使える") {
	World w;
	w.status("site-a", report());
	w.status("site-b", report());
	const auto approved = [](const std::string& id, const std::string& task, const std::string& card) {
		return claim_body(id, task, Json{{"check", Json{{"rulesVersion", 1}, {"result", "approved"}, {"cardId", card}}}});
	};
	LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-1", "t1", "k1")), std::string("approval_not_found"));
	for (const auto* text : {"断る", "うーん", "はい、やめてください"}) {
		w.answer_card("site-a", "k1", text);
		LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-1", "t1", "k1")), std::string("approval_not_found"));
	}
	w.net.now += kMinute;
	w.answer_card("site-a", "k1", "承認: 本番には触らない");
	//ほかの拠点は、その承認を使えない
	LAPILLI_CHECK_EQ(w.refusal("site-b", approved("b-1", "t1", "k1")), std::string("approval_not_found"));
	LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-1", "t1", "k1")), std::string());
	LAPILLI_CHECK(w.admin_view().at("claims").at(0).at("approved").get<bool>());
	LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-2", "t2", "k1")), std::string("approval_used"));
	w.finish("site-a", "a-1", "failed");
	LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-3", "t1", "k1")), std::string("approval_used"));
	//始めずに返した作業の承認は、まだ使っていない
	w.answer_card("site-a", "k2", "承認");
	LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-4", "t4", "k2")), std::string());
	w.finish("site-a", "a-4", "returned");
	LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-5", "t4", "k2")), std::string());
	//受け取り済みの返事でも確かめられ、最後の返事が断りなら通さない
	w.answer_card("site-a", "k3", "承認");
	w.answers->ack("site-a", {"answer-" + std::to_string(w.serial)}, w.net.now);
	w.net.now += kMinute;
	w.answer_card("site-a", "k3", "断る");
	LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-6", "t6", "k3")), std::string("approval_not_found"));
	w.deps.answers = nullptr;
	LAPILLI_CHECK_EQ(w.refusal("site-a", approved("a-7", "t7", "k2")), std::string("approval_not_found"));
}

LAPILLI_TEST("Cc のほかの機能が受け持つ作業は渡さない") {
	World w;
	auto db = w.net.files.open();
	db.exec("CREATE TABLE desk_requests (id TEXT, task_reference TEXT); CREATE TABLE launch_proposals (id TEXT, task_reference TEXT, state TEXT); CREATE TABLE knowledge_flow_jobs (id TEXT, task_ref TEXT);"
			"CREATE TABLE taskflow_task_state (task_path TEXT, source_session TEXT, delegation_run_id TEXT)");
	db.exec("INSERT INTO desk_requests VALUES ('1','actio:desk'); INSERT INTO launch_proposals VALUES ('1','actio:proposal','approved'), ('2','actio:rejected','rejected');"
			"INSERT INTO knowledge_flow_jobs VALUES ('1','actio:knowledge'); INSERT INTO taskflow_task_state VALUES ('actio:session','s',NULL), ('actio:run',NULL,'r'), ('actio:free',NULL,NULL)");
	w.status("site-a", report());
	for (const auto* task : {"desk", "proposal", "knowledge", "session", "run"}) LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body(std::string("a-") + task, task)), std::string("held_by_concordia"));
	for (const auto* task : {"rejected", "free"}) LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body(std::string("a-") + task, task)), std::string());
}

LAPILLI_TEST("見失った作業は、結果が分からないまま誰にも渡さず、人が空ける") {
	World w;
	w.status("site-a", report());
	w.status("site-b", report());
	w.refusal("site-a", claim_body("a-1", "t1"));
	LAPILLI_CHECK_EQ(w.release("site-a", "a-1").error(), std::string("still_held"));
	//一覧に無い = その Nexus が見失った
	LAPILLI_CHECK(w.status("site-a", report()).body.at("notHeld").empty());
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-1", "t1")), std::string("result_unknown"));
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-1", "t1")), std::string("result_unknown"));
	//まだ持っていたと分かれば戻る
	w.status("site-a", report(Json::array({"a-1"})));
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-1", "t1")), std::string("held"));
	w.status("site-a", report());
	LAPILLI_CHECK_EQ(w.release("site-a", "a-1", InboundSites::user("user-a")).status, 403);
	LAPILLI_CHECK_EQ(w.release("site-b", "a-1").error(), std::string("claim_not_found"));
	LAPILLI_CHECK_EQ(w.release("site-a", "a-1").status, 200);
	LAPILLI_CHECK_EQ(w.release("site-a", "a-1").error(), std::string("claim_not_found"));
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-1", "t1")), std::string());
	//空けた後に前の Nexus が戻ってきたら、もう持っていないと知らせる
	LAPILLI_CHECK(same(w.status("site-a", report(Json::array({"a-1"}))).body.at("notHeld"), Json::array({"a-1"}), "not held"));
	//結果が後から届けば、その結果で終わる
	w.refusal("site-a", claim_body("a-2", "t2"));
	w.status("site-a", report());
	w.finish("site-a", "a-2", "completed");
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-2", "t2")), std::string("already_finished"));
}

LAPILLI_TEST("報告の途絶えた拠点と失効した拠点の作業は、不明と見せて勝手に渡し直さない") {
	World w;
	w.status("site-a", report());
	w.refusal("site-a", claim_body("a-1", "t1"));
	w.net.now += 16 * kMinute;
	w.status("site-b", report());
	auto view = w.admin_view();
	LAPILLI_CHECK_EQ(view.at("claims").at(0).at("state").get<std::string>(), std::string("unknown"));
	LAPILLI_CHECK(view.at("claims").at(0).at("releasable").get<bool>());
	LAPILLI_CHECK_EQ(view.at("sites").at(0).at("state").get<std::string>(), std::string("unknown"));
	LAPILLI_CHECK(!view.at("sites").at(0).at("running").get<bool>());
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-1", "t1")), std::string("held"));
	w.store.forget("site-a");
	LAPILLI_CHECK_EQ(w.admin_view().at("sites").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-1", "t1")), std::string("result_unknown"));
	LAPILLI_CHECK_EQ(w.release("site-a", "a-1").status, 200);
	LAPILLI_CHECK_EQ(w.refusal("site-b", claim_body("b-1", "t1")), std::string());
}

LAPILLI_TEST("画面には全部の拠点を TS 版の形で合わせ、本人には自分の分だけを見せる") {
	World w;
	const auto line = [](const char* key, const char* name, bool on, const Json& some) { return Json{{key, name}, {"enabled", on}, {"counts", counts(some)}}; };
	auto view = w.admin_view();
	LAPILLI_CHECK_EQ(view.at("effective").at("reasons").at(0).at("code").get<std::string>(), std::string("no_report"));
	LAPILLI_CHECK_EQ(view.at("tasksState").get<std::string>(), std::string("stale"));
	LAPILLI_CHECK_EQ(view.at("projects").size(), std::size_t{2});
	w.status("site-a", report(Json::array(), Json{{"projects", Json::array({line("code", "Cc", true, {{"waiting", 4}, {"processing", 1}}), line("code", "Zz", true, Json::object())})},
		{"categories", Json::array({line("label", "運用改善", false, {{"waiting", 1}})})}, {"totals", counts({{"waiting", 5}, {"processing", 1}})}, {"slots", Json{{"used", 1}, {"limit", 3}}}}));
	w.status("site-b", report(Json::array(), Json{{"switchedOn", false}, {"running", false}, {"stopReasons", Json::array({"switched_off"})}, {"stampede", true},
		{"projects", Json::array({line("code", "Cc", false, {{"waiting", 6}, {"processing", 2}})})}, {"totals", counts({{"waiting", 6}, {"processing", 2}})}, {"slots", Json{{"used", 2}, {"limit", 5}}}}));
	w.refusal("site-a", claim_body("a-1", "t1"));
	view = w.admin_view();
	LAPILLI_CHECK(same(view.at("projects"), Json::array({Json{{"code", "Cc"}, {"project", "Concordia"}, {"enabled", true}, {"counts", counts({{"waiting", 6}, {"processing", 3}})}},
		Json{{"code", "Ai"}, {"project", "Amicii"}, {"enabled", false}, {"counts", counts()}}, Json{{"code", "Zz"}, {"project", "(Cc に未登録)"}, {"enabled", true}, {"counts", counts()}}}), "projects"));
	LAPILLI_CHECK(same(view.at("categories"), Json::array({Json{{"label", "運用改善"}, {"enabled", false}, {"available", true}, {"counts", counts({{"waiting", 1}})}}}), "categories"));
	LAPILLI_CHECK(same(view.at("totals"), counts({{"waiting", 6}, {"processing", 3}}), "totals"));
	LAPILLI_CHECK(same(view.at("slots"), Json{{"used", 3}, {"limit", 8}}, "slots"));
	LAPILLI_CHECK(same(view.at("effective"), Json{{"running", true}, {"reasons", Json::array()}}, "effective"));
	LAPILLI_CHECK(view.at("stampede").get<bool>());
	LAPILLI_CHECK_EQ(view.at("managedBy").get<std::string>(), std::string("nexus"));
	LAPILLI_CHECK_EQ(view.at("reportTime").get<std::string>(), std::string("04:00"));
	LAPILLI_CHECK_EQ(view.at("tasksState").get<std::string>(), std::string("ready"));
	LAPILLI_CHECK_EQ(view.at("sites").at(1).at("stopReasons").at(0).at("text").get<std::string>(), std::string("Nexus のオートループは OFF です。"));
	const auto mine = w.get("/v1/nexus/loop", InboundSites::user("user-a")).body;
	LAPILLI_CHECK_EQ(mine.at("sites").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(mine.at("claims").at(0).at("claimId").get<std::string>(), std::string("a-1"));
	const auto other = w.get("/v1/nexus/loop", InboundSites::user("user-b")).body;
	LAPILLI_CHECK_EQ(other.at("sites").at(0).at("siteId").get<std::string>(), std::string("site-b"));
	LAPILLI_CHECK(other.at("claims").empty());
	LAPILLI_CHECK(w.get("/v1/nexus/loop", InboundSites::user("nobody")).body.at("sites").empty());
	//スイッチを変える口は無い
	LAPILLI_CHECK_EQ(answer_of(http::handle_auto_loop(w.deps, InboundSites::request("PUT", "/v1/admin/auto-loop/Cc", R"({"enabled":true})"), InboundSites::admin())).error(), std::string("not_ported"));
	LAPILLI_CHECK_EQ(answer_of(http::handle_auto_loop(w.deps, InboundSites::request("PUT", "/v1/admin/auto-loop", "{}"), InboundSites::admin())).status, 405);
}

LAPILLI_TEST("日報は件数だけを 1 度送り、結果が分からなければ履歴と照らす") {
	World w;
	w.status("site-a", report());
	w.refusal("site-a", claim_body("a-1", "t1"));
	w.refusal("site-a", claim_body("a-2", "t2"));
	w.finish("site-a", "a-1", "completed");
	std::vector<Json> posted;
	std::vector<Json> history;
	bool answer = false;	//送れたが、応答を受け取れない
	const notify::DiscordRest rest({"https://discord.test/api", "token"}, [&](const lapilli::http::ClientRequest& request) {
		lapilli::http::ClientResponse response;
		response.status = 200;
		if (request.url.ends_with("/users/@me")) response.body = R"({"id":"99"})";
		else if (request.method == "GET") response.body = lapilli::json::stringify(Json(history));
		else {
			const auto body = lapilli::json::parse(request.body);
			posted.push_back(body);
			history.insert(history.begin(), Json{{"id", std::to_string(1500000000000000000 + static_cast<std::int64_t>(posted.size()))}, {"author", Json{{"id", "99"}}}, {"content", body.at("content")}});
			response.status = answer ? 200 : 500;
			response.body = answer ? lapilli::json::stringify(history.front()) : "{}";
		}
		return response;
	});
	loop::Reporter reporter(w.store, {&rest, [] { return std::optional<std::string>("123456789012345678"); }, {}});
	reporter.deliver();
	LAPILLI_CHECK(posted.empty());	//その日はまだ終わっていない
	w.net.now += 24 * kHour;
	reporter.deliver();
	LAPILLI_CHECK_EQ(posted.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(posted[0].at("content").get<std::string>(), std::string("オートループ日報 2026-12-25\n\n[Cc] 始めた 2・完了 1"));
	LAPILLI_CHECK(posted[0].at("allowed_mentions").at("parse").empty());
	reporter.deliver();
	w.net.now += 3 * kMinute;
	reporter.deliver();	//履歴にあったので送り直さない
	reporter.deliver();
	LAPILLI_CHECK_EQ(posted.size(), std::size_t{1});
	//動いていたが、作業が無かった日も出す
	answer = true;
	w.status("site-a", report(Json::array({"a-2"})));
	w.net.now += 24 * kHour;
	reporter.deliver();
	reporter.deliver();
	LAPILLI_CHECK_EQ(posted.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(posted[1].at("content").get<std::string>(), std::string("オートループ日報 2026-12-26\n\n処理したタスクは 0 件でした。"));
}

LAPILLI_TEST("終わった作業は 90 日で消し、持っている作業は消さない") {
	World w;
	w.status("site-a", report());
	w.refusal("site-a", claim_body("a-1", "t1"));
	w.refusal("site-a", claim_body("a-2", "t2"));
	w.finish("site-a", "a-1", "completed");
	w.net.now += 91 * 24 * kHour;
	LAPILLI_CHECK(w.store.sweep() > 0);
	LAPILLI_CHECK_EQ(w.store.open_claims().size(), std::size_t{1});
	w.status("site-a", report(Json::array({"a-2"})));
	LAPILLI_CHECK_EQ(w.refusal("site-a", claim_body("a-3", "t1")), std::string());
}

LAPILLI_TEST("組み立て: 旗には DB が要り、失効した拠点の作業は不明にする") {
	InboundSites net{kStart};
	std::vector<std::string> logs;
	app::AutoLoopRuntimeDeps deps;
	deps.log = [&](const std::string& line) { logs.push_back(line); };
	deps.clock = {[&] { return net.now; }, [] { return std::string("00000000-0000-4000-8000-000000000000"); }};
	deps.enabled = true;
	bool refused = false;
	try {
		app::AutoLoopRuntime without_db(deps);
	} catch (const std::runtime_error&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
	deps.open_db = [&] { return net.files.open(); };
	//設定を認める機能が切なら、点けない
	refused = false;
	try {
		app::AutoLoopRuntime without_settings(deps);
	} catch (const std::runtime_error&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
	deps.settings_approved = [](const std::string&) { return true; };
	app::AutoLoopRuntime runtime(deps);
	http::RouteDeps routes;
	routes.nexus.sites = &net.sites;
	routes.nexus.owners = net.owners;
	int disconnected = 0;
	routes.federation_sites.disconnect_site = [&](const std::string&) { ++disconnected; };
	runtime.connect(routes);
	LAPILLI_CHECK(!logs.empty());
	const auto send = [&](const char* path, const Json& body) { return answer_of(http::handle_auto_loop(routes.auto_loop, net.signed_request("site-a", "POST", path, body.dump()), {})); };
	LAPILLI_CHECK_EQ(send("/v1/nexus/loop", report()).status, 200);
	LAPILLI_CHECK(send("/v1/nexus/loop/claims", claim_body("a-1", "t1")).body.at("granted").get<bool>());
	routes.federation_sites.disconnect_site("site-a");
	LAPILLI_CHECK_EQ(disconnected, 1);
	const auto view = answer_of(http::handle_auto_loop(routes.auto_loop, InboundSites::request("GET", "/v1/admin/auto-loop"), InboundSites::admin())).body;
	LAPILLI_CHECK(view.at("sites").empty());
	LAPILLI_CHECK_EQ(view.at("claims").at(0).at("state").get<std::string>(), std::string("unknown"));
	runtime.start();
	runtime.stop();
}
