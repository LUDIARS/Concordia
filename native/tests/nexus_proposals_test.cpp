// Domain: nexus-intake
// Nexus からの辞書の更新の提案 (計画の決定 71): 受ける形の検査・再送・見せる範囲・差分・採用と却下・結果の受け渡し・メモリの承諾。
// TS 版に同じ物は無いので、突き合わせは無い。辞書の側の版の進み方は dictionary_test が TS 版と照らしている。
#include "app/nexus_inbound.hpp"
#include "app/proposal_dictionary.hpp"
#include "dictionary/memories.hpp"
#include "dictionary/rules.hpp"
#include "app/sharing_runtime.hpp"
#include "dictionary/sharing.hpp"
#include "dictionary/skills.hpp"
#include "http/change_proposal_routes.hpp"
#include "nexus/line_diff.hpp"
#include "nexus_inbound_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

lapilli::sqlite::Database with_dictionary(lapilli::sqlite::Database db) {
	dictionary::ensure_rules_schema(db);
	dictionary::ensure_skills_schema(db);
	dictionary::ensure_memories_schema(db);
	return db;
}

struct Fixture {
	InboundSites net{*shared::parse_iso_ms("2026-12-24T01:30:00Z")};
	org::Store dictionary{with_dictionary(net.files.open()), dictionary::integer_columns()};
	std::unique_ptr<org::Store> sharing = app::open_sharing_store(net.files.open());
	int ids = 0;
	org::Clock clock{[this] { return net.now; }, [this] { return "id-" + std::to_string(++ids); }};
	app::ProposalDictionary port{dictionary, dictionary, *sharing, clock};
	nexus::ProposalStore store{net.files.open(), 180};
	nexus::ProposalReview review{store, port};
	http::ChangeProposalRouteDeps deps{&net.sites, &store, &review, &port, &dictionary, true, true, true, net.owners, clock.now_ms, clock.new_uuid};

	Answer call(const lapilli::http::ServerRequest& request, const http::RequestContext& who = {}) { return answer_of(http::handle_change_proposals(deps, request, who)); }
	Answer send(const std::string& site, const Json& body) { return call(net.signed_request(site, "POST", "/v1/nexus/proposals", body.dump())); }
	Answer nexus_get(const std::string& site, const std::string& rest) { return call(net.signed_request(site, "GET", "/v1/nexus/proposals" + rest)); }
	Answer get(const std::string& target, const http::RequestContext& who) { return call(InboundSites::request("GET", target), who); }
	Answer decide(const std::string& id, const std::string& what, const Json& body, const http::RequestContext& who = InboundSites::admin()) {
		return call(InboundSites::request("POST", "/v1/dictionary-proposals/" + id + "/" + what, body.dump()), who);
	}
	[[nodiscard]] Json proposal(const std::string& id, const std::string& kind, const std::string& key, const Json& base, const std::string& content, const Json& more = Json::object()) const {
		Json out{{"schemaVersion", 1}, {"proposalId", id}, {"kind", kind}, {"key", key}, {"baseVersion", base}, {"content", content}, {"reason", "手順が古い"}, {"proposedAt", shared::format_iso_ms(net.now - 1000)}};
		if (kind == "memory") out["sharedByOwner"] = true;
		out.update(more);
		return out;
	}
	//送って採用する。採用した後の版
	std::string adopt(const std::string& id, const std::string& kind, const std::string& key, const Json& base, const std::string& content) {
		const auto sent = send("site-a", proposal(id, kind, key, base, content));
		const auto done = decide(sent.body.at("id").get<std::string>(), "accept", {{"actor", "管理の人"}});
		LAPILLI_CHECK_EQ(done.status, 200);
		return done.body.at("proposal").at("resultVersion").get<std::string>();
	}
};

} // namespace

LAPILLI_TEST("スキル: 採用すると辞書に新しい版ができ、次の提案はその版を元にする") {
	Fixture f;
	const auto first = f.adopt("p-1", "skill", "deploy", nullptr, "# 配備\n一\n二\n");
	LAPILLI_CHECK_EQ(first, lapilli::crypto::sha256_hex("# 配備\n一\n二\n"));
	const auto sent = f.send("site-a", f.proposal("p-2", "skill", "deploy", first, "# 配備\n一\n三\n"));
	LAPILLI_CHECK_EQ(sent.body, (Json{{"ok", true}, {"id", "id-2"}, {"state", "pending"}, {"duplicate", false}}));
	const auto shown = f.get("/v1/dictionary-proposals/id-2", InboundSites::admin()).body.at("proposal");
	LAPILLI_CHECK_EQ(shown.at("outdated"), Json(false));
	LAPILLI_CHECK(shown.at("blockedBy").is_null());
	LAPILLI_CHECK_EQ(shown.at("diff"), (Json{{"against", first}, {"added", 1}, {"removed", 1}, {"coarse", false}, {"lines", Json::array({Json{{"op", "same"}, {"text", "# 配備"}},
		Json{{"op", "same"}, {"text", "一"}}, Json{{"op", "remove"}, {"text", "二"}}, Json{{"op", "add"}, {"text", "三"}}})}}));
	//受けただけでは辞書は変わらない
	LAPILLI_CHECK_EQ(dictionary::shared_versions(*f.sharing, "skill", "deploy").size(), std::size_t{1});
	const auto done = f.decide("id-2", "accept", {{"actor", "管理の人"}, {"note", "助かる"}});
	LAPILLI_CHECK_EQ(done.status, 200);
	LAPILLI_CHECK_EQ(done.body.at("proposal").at("state"), Json("accepted"));
	LAPILLI_CHECK_EQ(done.body.at("proposal").at("decidedBy"), Json("管理の人"));
	LAPILLI_CHECK_EQ(dictionary::shared_versions(*f.sharing, "skill", "deploy").size(), std::size_t{2});	//同じ秒の採用でも順が決まる
	LAPILLI_CHECK_EQ(f.nexus_get("site-b", "/base?kind=skill&key=deploy").body.at("version"), Json(lapilli::crypto::sha256_hex("# 配備\n一\n三\n")));
	LAPILLI_CHECK_EQ(f.decide("id-2", "accept", {{"actor", "x"}}).error(), std::string("proposal_already_decided"));
	LAPILLI_CHECK_EQ(f.decide("id-2", "reject", {{"actor", "x"}, {"reason", "y"}}).status, 409);
}

LAPILLI_TEST("ルール: 直すと版が 1 つ進んで履歴に残る。無いルールは切ったまま作る。断られるルールは提案のまま残る") {
	Fixture f;
	LAPILLI_CHECK_EQ(f.adopt("p-1", "rule", "review-first", nullptr, "先にレビューを頼む"), std::string("1"));
	auto rule = *dictionary::find_rule(f.dictionary, "review-first");
	LAPILLI_CHECK_EQ(rule.at("enabled"), Json(0));
	LAPILLI_CHECK_EQ(f.adopt("p-2", "rule", "review-first", "1", "先にテストを通し、それからレビューを頼む"), std::string("2"));
	const auto versions = dictionary::rule_versions(f.dictionary, "review-first");
	LAPILLI_CHECK_EQ(versions.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(versions.at(0).at("note"), Json("proposal site-a/p-2 accepted by 管理の人"));
	const auto refused = f.send("site-a", f.proposal("p-3", "rule", "review-first", "2", "30 分ごとに進捗確認をする"));
	const auto answer = f.decide(refused.body.at("id").get<std::string>(), "accept", {{"actor", "x"}});
	LAPILLI_CHECK_EQ(std::pair(answer.status, answer.error()), std::pair(422, std::string("dictionary_refused")));
	LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals", InboundSites::admin()).body.at("proposals").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(dictionary::find_rule(f.dictionary, "review-first")->at("revision"), Json(2));
}

LAPILLI_TEST("古い版への提案: そうと見せて、採用できない。もう同じ中身なら版を増やさず採用済みになる") {
	Fixture f;
	const auto v1 = f.adopt("p-1", "skill", "deploy", nullptr, "一\n");
	f.send("site-b", f.proposal("late", "skill", "deploy", v1, "一\n遅れた案\n"));
	f.send("site-b", f.proposal("new", "skill", "deploy", nullptr, "別の案\n"));
	f.send("site-b", f.proposal("same", "skill", "deploy", v1, "二\n"));
	const auto v2 = f.adopt("p-2", "skill", "deploy", v1, "二\n");
	const auto rows = f.get("/v1/dictionary-proposals", InboundSites::admin()).body.at("proposals");
	LAPILLI_CHECK_EQ(rows.size(), std::size_t{3});
	for (const auto& row : rows) {
		const bool same = row.at("proposalId") == "same";
		LAPILLI_CHECK_EQ(row.at("outdated"), Json(!same));
		LAPILLI_CHECK_EQ(row.at("blockedBy"), same ? Json(nullptr) : Json("base_version_outdated"));
		LAPILLI_CHECK_EQ(row.at("currentVersion"), Json(v2));
		const auto got = f.decide(row.at("id").get<std::string>(), "accept", {{"actor", "x"}});
		if (same) {
			LAPILLI_CHECK_EQ(got.body.at("proposal").at("resultVersion"), Json(v2));
			continue;
		}
		LAPILLI_CHECK_EQ(got.status, 409);
		LAPILLI_CHECK_EQ(got.body, (Json{{"error", "base_version_outdated"}, {"baseVersion", row.at("baseVersion")}, {"currentVersion", v2}}));
	}
	LAPILLI_CHECK_EQ(dictionary::shared_versions(*f.sharing, "skill", "deploy").size(), std::size_t{2});
	//無い物を直す提案も、古い版への提案
	const auto gone = f.send("site-a", f.proposal("gone", "skill", "missing", "abc", "x"));
	LAPILLI_CHECK_EQ(f.decide(gone.body.at("id").get<std::string>(), "accept", {{"actor", "x"}}).error(), std::string("base_version_outdated"));
}

LAPILLI_TEST("メモリ: 承諾の印が無ければ受けない。採用した分だけ組織に見え、取り下げると全部の版が消える") {
	Fixture f;
	auto body = f.proposal("m-1", "memory", "build-tips", nullptr, "並列は 2 まで");
	body.erase("sharedByOwner");
	const std::string refused = "body.sharedByOwner: must be true for a memory (the owner has to agree before it leaves their Nexus)";
	LAPILLI_CHECK_EQ(f.send("site-a", body).detail(), refused);
	body["sharedByOwner"] = false;
	LAPILLI_CHECK_EQ(f.send("site-a", body).detail(), refused);
	LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals?state=all", InboundSites::admin()).body.at("proposals"), Json::array());	//断った物は残さない
	const auto v1 = f.adopt("m-1", "memory", "build-tips", nullptr, "並列は 2 まで");
	f.net.now += 1000;
	f.adopt("m-2", "memory", "build-tips", v1, "並列は 3 まで");
	f.send("site-a", f.proposal("m-3", "memory", "waiting", nullptr, "まだ採用していない"));
	const auto seen = f.get("/v1/shared-memories", InboundSites::user("user-b")).body.at("memories");
	LAPILLI_CHECK_EQ(seen.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(seen.at(0).at("content"), Json("並列は 3 まで"));
	LAPILLI_CHECK_EQ(seen.at(0).at("revision"), Json(2));
	LAPILLI_CHECK(!seen.at(0).contains("siteId"));	//誰のメモリかは管理者にだけ
	LAPILLI_CHECK_EQ(f.get("/v1/shared-memories", InboundSites::admin()).body.at("memories").at(0).at("siteId"), Json("site-a"));
	LAPILLI_CHECK_EQ(f.get("/v1/shared-memories/build-tips", InboundSites::admin()).body.at("versions").size(), std::size_t{2});
	//却下しても採用しても、提案の側に中身を残さない
	const auto waiting = f.get("/v1/dictionary-proposals", InboundSites::admin()).body.at("proposals").at(0).at("id").get<std::string>();
	LAPILLI_CHECK_EQ(f.decide(waiting, "reject", {{"actor", "x"}, {"reason", "組織には要らない"}}).body.at("proposal").at("sizeBytes"), Json(0));
	auto away = InboundSites::request("DELETE", "/v1/shared-memories/build-tips");
	LAPILLI_CHECK_EQ(f.call(away, InboundSites::user("user-a")).status, 403);
	LAPILLI_CHECK_EQ(f.call(away, InboundSites::admin()).status, 200);
	LAPILLI_CHECK_EQ(f.call(away, InboundSites::admin()).status, 404);
	LAPILLI_CHECK_EQ(f.net.files.open().prepare("SELECT 1 FROM nexus_change_proposals WHERE content LIKE '%並列%'").first([](const auto&) { return 1; }).has_value(), false);
}

LAPILLI_TEST("Inject: 新しい文は配る辞書に入り、Cc が初めから持つ文は差し込みの編集の次の版になる。鍵の形は採用しない") {
	Fixture f;
	const auto v1 = f.adopt("i-1", "inject", "start-note", nullptr, "最初に読む文");
	const auto row = dictionary::find_shared(*f.sharing, "inject", "start-note");
	LAPILLI_CHECK_EQ(std::pair(row->at("version"), row->at("sha256")), std::pair(Json(1), Json(v1)));
	LAPILLI_CHECK_EQ(f.nexus_get("site-a", "/base?kind=inject&key=start-note").body.at("connected"), Json(true));

	const auto base = f.nexus_get("site-a", "/base?kind=inject&key=session.work_policy").body.at("version").get<std::string>();
	const auto now = f.port.current("inject", "session.work_policy");
	const auto next = f.adopt("i-2", "inject", "session.work_policy", base, now->content + "\n足した行\n");
	LAPILLI_CHECK(next != base);
	LAPILLI_CHECK_EQ(f.port.current("inject", "session.work_policy")->version, next);
	const auto late = f.send("site-a", f.proposal("i-3", "inject", "session.work_policy", base, "古い案"));
	LAPILLI_CHECK_EQ(f.decide(late.body.at("id").get<std::string>(), "accept", {{"actor", "x"}}).status, 409);
	LAPILLI_CHECK(f.port.write({"skill", "deploy", std::nullopt, "DEPLOY_TOKEN=" + std::string("a1b2c3d4e5f6a7b8c9d0e1f2"), "p", "site-a", "x"}).status == nexus::DictionaryWriteResult::Status::refused);
}

LAPILLI_TEST("再送: 同じ提案は 1 度だけ残る。同じ ID で中身が違えば断る。待っている提案は拠点ごとに 100 件まで") {
	Fixture f;
	const auto body = f.proposal("p-1", "skill", "deploy", nullptr, "一");
	const auto first = f.send("site-a", body);
	const auto again = f.send("site-a", body);
	LAPILLI_CHECK_EQ(again.body.at("duplicate"), Json(true));
	LAPILLI_CHECK_EQ(again.body.at("id"), first.body.at("id"));
	auto changed = body;
	changed["content"] = "二";
	LAPILLI_CHECK_EQ(f.send("site-a", changed).error(), std::string("proposal_id_reused"));
	LAPILLI_CHECK(f.send("site-b", body).body.at("id") != first.body.at("id"));	//よその拠点の同じ ID は別の提案
	f.decide(first.body.at("id").get<std::string>(), "reject", {{"actor", "x"}, {"reason", "y"}});
	LAPILLI_CHECK_EQ(f.send("site-a", body).body.at("state"), Json("rejected"));
	for (int i = 0; i < 100; ++i) LAPILLI_CHECK_EQ(f.send("site-a", f.proposal("n-" + std::to_string(i), "skill", "deploy", nullptr, "一")).status, 200);
	LAPILLI_CHECK_EQ(f.send("site-a", f.proposal("n-100", "skill", "deploy", nullptr, "一")).error(), std::string("too_many_pending"));
	LAPILLI_CHECK_EQ(f.send("site-b", f.proposal("n-100", "skill", "deploy", nullptr, "一")).status, 200);
}

LAPILLI_TEST("見えるのは管理者と出した本人だけ: 他人の提案は一覧に出ず、開いても無いのと同じ") {
	Fixture f;
	const auto id = f.send("site-a", f.proposal("p-1", "memory", "note", nullptr, "本人のメモ")).body.at("id").get<std::string>();
	const auto target = "/v1/dictionary-proposals/" + id;
	LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals", InboundSites::user("user-a")).body.at("proposals").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.get(target, InboundSites::user("user-a")).body.at("proposal").at("content"), Json("本人のメモ"));
	for (const auto& other : {InboundSites::user("user-b"), http::RequestContext{}}) {
		LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals?state=all", other).body.at("proposals"), Json::array());
		LAPILLI_CHECK_EQ(f.get(target, other).status, 404);
	}
	LAPILLI_CHECK(!f.get("/v1/dictionary-proposals", InboundSites::admin()).body.at("proposals").at(0).contains("content"));
	LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals?state=open", InboundSites::admin()).error(), std::string("invalid_state"));
}

LAPILLI_TEST("決めるのは管理トークンと、誰が: 名乗りの無い採用・理由の無い却下は断る") {
	Fixture f;
	const auto id = f.send("site-a", f.proposal("p-1", "skill", "deploy", nullptr, "一")).body.at("id").get<std::string>();
	LAPILLI_CHECK_EQ(f.decide(id, "accept", {{"actor", "x"}}, InboundSites::user("user-a")).status, 403);
	http::RequestContext missing;
	missing.admin_actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(f.decide(id, "accept", {{"actor", "x"}}, missing).status, 401);
	LAPILLI_CHECK_EQ(f.decide(id, "accept", Json::object()).detail(), std::string("body.actor: required"));
	LAPILLI_CHECK_EQ(f.decide(id, "accept", {{"actor", " "}}).detail(), std::string("body.actor: required"));
	LAPILLI_CHECK_EQ(f.decide(id, "accept", {{"actor", "x"}, {"force", true}}).detail(), std::string("body.force: unknown key"));
	LAPILLI_CHECK_EQ(f.decide(id, "reject", {{"actor", "x"}}).detail(), std::string("body.reason: required"));
	LAPILLI_CHECK_EQ(f.decide("nope", "reject", {{"actor", "x"}, {"reason", "y"}}).status, 404);
	//SSO で名乗った人がいれば、本文の名前より確かなその ID を残す
	auto person = InboundSites::admin();
	person.viewer.user_id = "user-z";
	LAPILLI_CHECK_EQ(f.decide(id, "accept", {{"actor", "別の名前"}}, person).body.at("proposal").at("decidedBy"), Json("user-z"));
}

LAPILLI_TEST("結果: 決まった分だけを出した拠点が取りに来て、受け取った印を付けるまで返る") {
	Fixture f;
	const auto id = f.send("site-a", f.proposal("p-1", "skill", "deploy", nullptr, "一")).body.at("id").get<std::string>();
	f.send("site-a", f.proposal("p-2", "skill", "other", nullptr, "二"));
	const Json empty{{"schemaVersion", 1}, {"results", Json::array()}};
	LAPILLI_CHECK_EQ(f.nexus_get("site-a", "/results").body, empty);
	f.decide(id, "reject", {{"actor", "管理の人"}, {"reason", "今の手順のままでよい"}});
	const Json one{{"proposalId", "p-1"}, {"kind", "skill"}, {"key", "deploy"}, {"result", "rejected"}, {"version", nullptr}, {"note", "今の手順のままでよい"}, {"decidedBy", "管理の人"},
		{"decidedAt", "2026-12-24T01:30:00.000Z"}};
	LAPILLI_CHECK_EQ(f.nexus_get("site-a", "/results").body.at("results"), Json::array({one}));
	LAPILLI_CHECK_EQ(f.nexus_get("site-b", "/results").body, empty);
	const auto ack = [&](const std::string& site, const Json& body) { return f.call(f.net.signed_request(site, "POST", "/v1/nexus/proposals/results/ack", body.dump())); };
	LAPILLI_CHECK_EQ(ack("site-b", {{"proposalIds", {"p-1"}}}).body.at("acked"), Json(0));
	LAPILLI_CHECK_EQ(f.nexus_get("site-a", "/results").body.at("results").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(ack("site-a", {{"proposalIds", {"p-1", "p-2", "p-9"}}}).body.at("acked"), Json(1));	//待っている p-2 には付かない
	LAPILLI_CHECK_EQ(f.nexus_get("site-a", "/results").body, empty);
	LAPILLI_CHECK_EQ(ack("site-a", {{"ids", Json::array()}}).status, 400);
	//決まった提案は保存期間の後に消え、待っている提案は残る
	constexpr std::int64_t kDay = 24LL * 60 * 60 * 1000;
	LAPILLI_CHECK_EQ(f.store.sweep(f.net.now + 180 * kDay), std::int64_t{0});
	LAPILLI_CHECK_EQ(f.store.sweep(f.net.now + 180 * kDay + 1), std::int64_t{1});
	LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals?state=all", InboundSites::admin()).body.at("proposals").size(), std::size_t{1});
}

LAPILLI_TEST("受けない物: 知らない鍵・鍵の形・書き忘れた元の版・道の入った名前・大きすぎる中身") {
	Fixture f;
	const auto detail = [&](const Json& more, const std::string& kind = "skill") { return f.send("site-a", f.proposal("bad", kind, "deploy", nullptr, "一", more)).detail(); };
	LAPILLI_CHECK_EQ(detail({{"transcript", "x"}}), std::string("body.transcript: unknown key"));
	LAPILLI_CHECK_EQ(detail({{"kind", "hook"}}), std::string("body.kind: unexpected value"));
	LAPILLI_CHECK_EQ(detail({{"sharedByOwner", true}}), std::string("body.sharedByOwner: only for a memory"));
	for (const char* key : {"../x", "a/b", "a..b", ".hidden", "a b", "手順"}) LAPILLI_CHECK_EQ(detail({{"key", key}}), std::string("body.key: only letters, digits and ._- are allowed"));
	auto forgot = f.proposal("bad", "skill", "deploy", nullptr, "一");
	forgot.erase("baseVersion");
	LAPILLI_CHECK_EQ(f.send("site-a", forgot).detail(), std::string("body.baseVersion: required (null for a new entry)"));
	const auto secret = detail({{"content", "手順\nAPI_KEY=a1b2c3d4e5f6a7b8c9d0e1f2\n"}});
	LAPILLI_CHECK_EQ(secret, std::string("body.content: looks like a credential (assigned credential)"));
	LAPILLI_CHECK_EQ(detail({{"reason", "ghp_a1b2c3d4e5f6a7b8c9d0"}}), std::string("body.reason: looks like a credential (API key)"));
	LAPILLI_CHECK_EQ(detail({{"content", " \n"}}), std::string("body.content: must not be blank"));
	LAPILLI_CHECK_EQ(detail({{"content", std::string(128 * 1024 + 1, 'a')}}), std::string("body.content: length must be 1..131072"));
	LAPILLI_CHECK_EQ(detail({{"content", std::string(4001, 'a')}}, "rule"), std::string("body.content: at most 4000 characters for a rule"));
	LAPILLI_CHECK_EQ(f.call(f.net.signed_request("site-a", "POST", "/v1/nexus/proposals", std::string(512 * 1024 + 1, ' '))).detail(), std::string("body: too large"));
	LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals?state=all", InboundSites::admin()).body.at("proposals"), Json::array());
}

LAPILLI_TEST("旗と守り: 切なら受けず決めず、読むのは動く。辞書の書き込みの旗が無ければ採用だけ断る。ソロでは無い") {
	Fixture f;
	const auto body = f.proposal("p-1", "skill", "deploy", nullptr, "一");
	const auto id = f.send("site-a", body).body.at("id").get<std::string>();
	f.deps.dictionary_write_enabled = false;
	LAPILLI_CHECK_EQ(f.decide(id, "accept", {{"actor", "x"}}).error(), std::string("org_write_disabled"));
	f.deps.enabled = false;
	LAPILLI_CHECK_EQ(f.send("site-a", body).error(), std::string("nexus_proposals_disabled"));
	LAPILLI_CHECK_EQ(f.decide(id, "reject", {{"actor", "x"}, {"reason", "y"}}).error(), std::string("nexus_proposals_disabled"));
	LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals", InboundSites::admin()).body.at("proposals").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.nexus_get("site-a", "/results").status, 200);
	LAPILLI_CHECK_EQ(f.call(InboundSites::request("POST", "/v1/nexus/proposals", body.dump())).status, 401);
	LAPILLI_CHECK_EQ(f.call(InboundSites::request("GET", "/v1/nexus/proposals")).status, 405);
	LAPILLI_CHECK_EQ(f.call(InboundSites::request("GET", "/v1/nexus/proposals/nope")).status, 404);
	f.deps.org_mode = false;
	LAPILLI_CHECK_EQ(f.get("/v1/dictionary-proposals", InboundSites::admin()).status, 404);
	LAPILLI_CHECK(!app::read_nexus_inbound_options(env_of(Json::object())).proposals);
}

LAPILLI_TEST("行の差分: 同じ・足す・消す・大きすぎる変更") {
	const auto shape = [](const nexus::LineDiff& diff) {
		std::string out;
		for (const auto& line : diff.lines) out += std::string(1, line.op) + line.text + "|";
		return out;
	};
	LAPILLI_CHECK_EQ(shape(nexus::diff_lines("", "a\nb\n")), std::string("+a|+b|"));
	LAPILLI_CHECK_EQ(shape(nexus::diff_lines("a\nb", "a\nb\n")), std::string(" a| b|"));
	LAPILLI_CHECK_EQ(shape(nexus::diff_lines("a\nb\nc\nd\n", "a\nx\nc\nd\ne\n")), std::string(" a|-b|+x| c| d|+e|"));
	LAPILLI_CHECK_EQ(shape(nexus::diff_lines("a\na\n", "a\n")), std::string(" a|-a|"));
	std::string before, after;
	for (int i = 0; i < 2100; ++i) {
		before += "b" + std::to_string(i) + "\n";
		after += "a" + std::to_string(i) + "\n";
	}
	const auto big = nexus::diff_lines("同じ\n" + before, "同じ\n" + after);
	LAPILLI_CHECK(big.coarse);
	LAPILLI_CHECK_EQ(big.lines.size(), std::size_t{4201});
	LAPILLI_CHECK_EQ(big.added, std::size_t{2100});
}
