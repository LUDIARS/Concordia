// Domain: nexus-intake
// Nexus → Cc の観測とカードの受け口 (spec/feature/nexus-cc-intake.md、計画の決定 26)
#include "control_cards/schema.hpp"
#include "federation/sites_repo.hpp"
#include "nexus/answers.hpp"
#include "http/nexus_routes.hpp"
#include "nexus/intake.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <stdexcept>

using namespace concordia;
using lapilli::http::ServerRequest;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

constexpr std::int64_t kNow = 1765700000000;	//2025-12-14 頃

Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

control_cards::ControlCardRepository fresh_cards() {
	auto db = memory_db();
	control_cards::ensure_schema(db);
	return control_cards::ControlCardRepository(std::move(db));
}

std::string observation(const std::string& run, int revision, const std::string& state = "active") {
	Json o = Json::object();
	o["schemaVersion"] = 1;
	o["eventId"] = "ev-" + run + "-" + std::to_string(revision);
	o["source"] = "nexus";
	o["provider"] = "claude-code";
	o["environment"] = "pc";
	o["nativeSessionId"] = run;
	o["observedAt"] = "2026-12-14T10:00:00.000Z";
	o["revision"] = revision;
	o["state"] = state;
	return lapilli::json::stringify(o);
}

std::string report(bool complete, const std::vector<std::string>& observations) {
	std::string items;
	for (const auto& o : observations) items += (items.empty() ? "" : ",") + o;
	return R"({"schemaVersion":1,"snapshot":{"snapshotId":"snap-1","complete":)" + std::string(complete ? "true" : "false") +
		R"(,"observedAt":"2026-12-14T10:00:00.000Z"},"observations":[)" + items + "]}";
}

std::string card(const std::string& id, const std::string& summary = "判断が要る") {
	Json c = Json::object();
	c["cardId"] = id;
	c["runId"] = "run-1";
	c["kind"] = "human_judgment";
	c["summary"] = summary;
	c["raisedAt"] = "2026-12-14T10:00:00.000Z";
	return lapilli::json::stringify(c);
}

std::string cards(bool complete, const std::vector<std::string>& items) {
	std::string joined;
	for (const auto& c : items) joined += (joined.empty() ? "" : ",") + c;
	return R"({"schemaVersion":1,"complete":)" + std::string(complete ? "true" : "false") + R"(,"cards":[)" + joined + "]}";
}

nexus::AnswerRepository fresh_answers() {
	auto db = memory_db();
	nexus::ensure_answer_schema(db);
	return nexus::AnswerRepository(std::move(db));
}

nexus::ObservationReport parsed_report(const std::string& body) {
	auto parsed = nexus::parse_observation_report(body);
	if (!parsed.value) throw std::runtime_error(parsed.error);
	return *parsed.value;
}

nexus::CardReport parsed_cards(const std::string& body) {
	auto parsed = nexus::parse_card_report(body);
	if (!parsed.value) throw std::runtime_error(parsed.error);
	return *parsed.value;
}

struct Fixture {
	std::int64_t now = kNow;
	int next = 0;
	federation::SitesRepo sites{memory_db(), shared::SecretBox(std::string(32, '\x07')), [this] { return now / 1000; }};
	nexus::ObservationStore store;
	control_cards::ControlCardRepository card_repo = fresh_cards();
	nexus::AnswerRepository answer_repo = fresh_answers();
	std::string token;
	Fixture() { token = *sites.create("site-a", std::nullopt); }
	http::NexusRouteDeps deps() {
		http::NexusRouteDeps d;
		d.sites = &sites;
		d.observations = &store;
		d.cards = &card_repo;
		d.answers = &answer_repo;
		d.owners = {{"site-a", "user-a"}};
		d.now_ms = [this] { return now; };
		d.new_id = [this] { return "card-" + std::to_string(++next); };
		return d;
	}
};

ServerRequest request(std::string method, std::string path, std::string body = {}, std::string remote = "127.0.0.1") {
	ServerRequest r;
	r.method = std::move(method);
	r.target = path;
	r.path = std::move(path);
	r.body = std::move(body);
	r.remote_address = std::move(remote);
	return r;
}

ServerRequest signed_post(const std::string& path, const std::string& body, const std::string& token, std::string remote = "127.0.0.1") {
	auto r = request("POST", path, body, std::move(remote));
	r.headers.emplace_back("x-concordia-site-id", "site-a");
	r.headers.emplace_back("authorization", "Bearer " + token);
	return r;
}

http::RequestContext viewer(std::optional<std::string> user, bool admin) {
	http::RequestContext c;
	c.viewer.user_id = std::move(user);
	c.viewer.is_admin = admin;
	return c;
}

Json body_of(const lapilli::http::ServerResponse& response) { return lapilli::json::parse(response.body); }

} // namespace

LAPILLI_TEST("観測の本文: 正しい形は通り、知らない鍵・違う値は場所付きで断る") {
	LAPILLI_CHECK(nexus::parse_observation_report(report(true, {observation("run-1", 1)})).value.has_value());
	const auto extra = nexus::parse_observation_report(R"({"schemaVersion":1,"snapshot":{"snapshotId":"s","complete":true,"observedAt":"2026-12-14T10:00:00.000Z"},"observations":[],"x":1})");
	LAPILLI_CHECK(!extra.value);
	LAPILLI_CHECK(extra.error.find("body") != std::string::npos);
	const auto version = nexus::parse_observation_report(R"({"schemaVersion":2,"snapshot":{"snapshotId":"s","complete":true,"observedAt":"2026-12-14T10:00:00.000Z"},"observations":[]})");
	LAPILLI_CHECK(!version.value);
	std::string bad_state = observation("run-1", 1, "flying");
	LAPILLI_CHECK(!nexus::parse_observation_report(report(true, {bad_state})).value);
	LAPILLI_CHECK(!nexus::parse_observation_report("not json").value);
	LAPILLI_CHECK(!nexus::parse_observation_report(std::string(70 * 1024, ' ')).value);
}

LAPILLI_TEST("カードの本文: 形を確かめ、種類と時刻を読む") {
	const auto ok = nexus::parse_card_report(cards(true, {card("c1")}));
	LAPILLI_CHECK(ok.value.has_value());
	LAPILLI_CHECK_EQ(ok.value->cards.size(), std::size_t{1});
	LAPILLI_CHECK(ok.value->cards[0].raised_at_ms > 0);
	LAPILLI_CHECK(!nexus::parse_card_report(R"({"schemaVersion":1,"complete":true,"cards":[{"cardId":"c1"}]})").value);
	LAPILLI_CHECK(!nexus::parse_card_report(R"({"schemaVersion":1,"complete":"yes","cards":[]})").value);
}

LAPILLI_TEST("観測の写し: 古い revision は無視し、complete は載っていない走行を消す") {
	nexus::ObservationStore store;
	auto r1 = store.apply("site-a", parsed_report(report(false, {observation("run-1", 2), observation("run-2", 1)})), kNow);
	LAPILLI_CHECK_EQ(r1.accepted, std::size_t{2});
	auto r2 = store.apply("site-a", parsed_report(report(false, {observation("run-1", 1, "ended")})), kNow);
	LAPILLI_CHECK_EQ(r2.ignored, std::size_t{1});
	auto view = store.view(kNow);
	LAPILLI_CHECK_EQ(view.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(view[0].entries.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(view[0].entries[0].observation.state, std::string("active"));
	auto r3 = store.apply("site-a", parsed_report(report(true, {observation("run-2", 2, "idle")})), kNow);
	LAPILLI_CHECK_EQ(r3.removed, std::size_t{1});
	view = store.view(kNow);
	LAPILLI_CHECK_EQ(view[0].entries.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(view[0].entries[0].observation.native_session_id, std::string("run-2"));
	//24 時間を過ぎたら忘れる
	LAPILLI_CHECK(store.view(kNow + nexus::kForgetAfterMs + 1).empty());
	store.apply("site-a", parsed_report(report(false, {observation("run-3", 1)})), kNow);
	store.forget("site-a");
	LAPILLI_CHECK(store.view(kNow).empty());
}

LAPILLI_TEST("カードの同期: 開く・写し直す・complete で閉じる・閉じたものは開き直す・捨てたものは開けない") {
	auto repo = fresh_cards();
	int next = 0;
	auto id = [&next] { return "card-" + std::to_string(++next); };
	auto r1 = nexus::sync_cards(repo, "site-a", "user-a", parsed_cards(cards(false, {card("c1"), card("c2")})), kNow, id);
	LAPILLI_CHECK_EQ(r1.opened, std::size_t{2});
	const auto c1 = repo.find_by_source("nexus-judgment:site-a", "c1");
	LAPILLI_CHECK(c1.has_value());
	LAPILLI_CHECK_EQ(*c1->owner_user_id, std::string("user-a"));
	LAPILLI_CHECK_EQ(*c1->session_id, std::string("run-1"));
	auto r2 = nexus::sync_cards(repo, "site-a", "user-a", parsed_cards(cards(true, {card("c1", "書き換えた")})), kNow + 1000, id);
	LAPILLI_CHECK_EQ(r2.refreshed, std::size_t{1});
	LAPILLI_CHECK_EQ(r2.closed, std::size_t{1});
	LAPILLI_CHECK_EQ(repo.find_by_source("nexus-judgment:site-a", "c1")->summary, std::string("書き換えた"));
	const auto c2 = repo.find_by_source("nexus-judgment:site-a", "c2");
	LAPILLI_CHECK(c2->state == control_cards::CardState::closed);
	LAPILLI_CHECK_EQ(*c2->close_reason, std::string("resolved_at_source"));
	//別の拠点のカードは complete でも閉じない
	nexus::sync_cards(repo, "site-ab", "nexus-site:site-ab", parsed_cards(cards(false, {card("x1")})), kNow, id);
	nexus::sync_cards(repo, "site-a", "user-a", parsed_cards(cards(true, {})), kNow + 2000, id);
	LAPILLI_CHECK(repo.find_by_source("nexus-judgment:site-ab", "x1")->state == control_cards::CardState::open);
	//閉じたものがまた載れば開き直す
	auto r3 = nexus::sync_cards(repo, "site-a", "user-a", parsed_cards(cards(false, {card("c2")})), kNow + 3000, id);
	LAPILLI_CHECK_EQ(r3.opened, std::size_t{1});
	LAPILLI_CHECK(repo.find_by_source("nexus-judgment:site-a", "c2")->state == control_cards::CardState::open);
}

LAPILLI_TEST("拠点と利用者の対応: 形を読み、無ければ管理者だけの持ち主にする") {
	const auto owners = nexus::parse_nexus_owners(" site-a = user-a , site-b=user-b ");
	LAPILLI_CHECK_EQ(owners.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(owners.at("site-a"), std::string("user-a"));
	LAPILLI_CHECK(nexus::parse_nexus_owners("").empty());
	bool threw = false;
	try {
		nexus::parse_nexus_owners("site-a");
	} catch (const std::invalid_argument&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	LAPILLI_CHECK_EQ(nexus::owner_for(owners, "site-c"), std::string("nexus-site:site-c"));
}

LAPILLI_TEST("受ける口: 名乗りが無い・違えば 401、公開側は 403、許していない接続元は 403、連合が無ければ 503") {
	Fixture f;
	auto deps = f.deps();
	const std::string body = report(true, {observation("run-1", 1)});
	const auto none = http::handle_nexus(deps, request("POST", "/v1/nexus/observations", body), viewer(std::nullopt, false));
	LAPILLI_CHECK_EQ(none->status, 401);
	const auto wrong = http::handle_nexus(deps, signed_post("/v1/nexus/observations", body, f.token + "x"), viewer(std::nullopt, false));
	LAPILLI_CHECK_EQ(wrong->status, 401);
	auto public_context = viewer(std::nullopt, false);
	public_context.public_side = true;
	const auto from_public = http::handle_nexus(deps, signed_post("/v1/nexus/observations", body, f.token), public_context);
	LAPILLI_CHECK_EQ(from_public->status, 403);
	LAPILLI_CHECK_EQ(body_of(*from_public)["error"].get<std::string>(), std::string("not_public"));
	const auto remote = http::handle_nexus(deps, signed_post("/v1/nexus/observations", body, f.token, "203.0.113.5"), viewer(std::nullopt, false));
	LAPILLI_CHECK_EQ(remote->status, 403);
	LAPILLI_CHECK_EQ(body_of(*remote)["error"].get<std::string>(), std::string("remote_not_allowed"));
	auto no_sites = deps;
	no_sites.sites = nullptr;
	LAPILLI_CHECK_EQ(http::handle_nexus(no_sites, signed_post("/v1/nexus/observations", body, f.token), viewer(std::nullopt, false))->status, 503);
	//取り消した拠点のトークンは通らない
	f.sites.revoke("site-a");
	LAPILLI_CHECK_EQ(http::handle_nexus(deps, signed_post("/v1/nexus/observations", body, f.token), viewer(std::nullopt, false))->status, 401);
}

LAPILLI_TEST("受ける口: 観測とカードを受け、形が違えば 400、他の口は 404/405") {
	Fixture f;
	auto deps = f.deps();
	const auto ok = http::handle_nexus(deps, signed_post("/v1/nexus/observations", report(true, {observation("run-1", 1)}), f.token),
		viewer(std::nullopt, false));
	LAPILLI_CHECK_EQ(ok->status, 200);
	LAPILLI_CHECK_EQ(body_of(*ok)["accepted"].get<int>(), 1);
	const auto bad = http::handle_nexus(deps, signed_post("/v1/nexus/observations", "{}", f.token), viewer(std::nullopt, false));
	LAPILLI_CHECK_EQ(bad->status, 400);
	LAPILLI_CHECK_EQ(body_of(*bad)["error"].get<std::string>(), std::string("invalid_body"));
	const auto sent = http::handle_nexus(deps, signed_post("/v1/nexus/cards", cards(true, {card("c1")}), f.token), viewer(std::nullopt, false));
	LAPILLI_CHECK_EQ(sent->status, 200);
	LAPILLI_CHECK_EQ(body_of(*sent)["opened"].get<int>(), 1);
	LAPILLI_CHECK_EQ(f.card_repo.list_open().size(), std::size_t{1});
	LAPILLI_CHECK_EQ(http::handle_nexus(deps, request("DELETE", "/v1/nexus/cards"), viewer(std::nullopt, true))->status, 405);
	LAPILLI_CHECK_EQ(http::handle_nexus(deps, request("GET", "/v1/nexus/quotas"), viewer(std::nullopt, true))->status, 404);
	LAPILLI_CHECK(!http::handle_nexus(deps, request("GET", "/v1/nexusx"), viewer(std::nullopt, true)).has_value());
}

LAPILLI_TEST("観測を見る口: 管理者は全拠点、持ち主は自分の拠点だけ、他の人には見えない") {
	Fixture f;
	auto deps = f.deps();
	f.store.apply("site-a", parsed_report(report(true, {observation("run-1", 1)})), kNow);
	f.store.apply("site-z", parsed_report(report(true, {observation("run-9", 1)})), kNow);
	const auto admin = body_of(*http::handle_nexus(deps, request("GET", "/v1/nexus/observations"), viewer(std::nullopt, true)));
	LAPILLI_CHECK_EQ(admin["sites"].size(), std::size_t{2});
	const auto owner = body_of(*http::handle_nexus(deps, request("GET", "/v1/nexus/observations"), viewer(std::string("user-a"), false)));
	LAPILLI_CHECK_EQ(owner["sites"].size(), std::size_t{1});
	LAPILLI_CHECK_EQ(owner["sites"][0]["site_id"].get<std::string>(), std::string("site-a"));
	LAPILLI_CHECK(!owner["sites"][0]["observations"][0]["stale"].get<bool>());
	const auto other = body_of(*http::handle_nexus(deps, request("GET", "/v1/nexus/observations"), viewer(std::string("user-b"), false)));
	LAPILLI_CHECK(other["sites"].empty());
	f.now = kNow + nexus::kStaleAfterMs + 1;
	const auto later = body_of(*http::handle_nexus(deps, request("GET", "/v1/nexus/observations"), viewer(std::string("user-a"), false)));
	LAPILLI_CHECK(later["sites"][0]["observations"][0]["stale"].get<bool>());
}

namespace {

ServerRequest answer_post(const std::string& card_id, const std::string& body, const std::string& type = "application/json") {
	auto r = request("POST", "/v1/control/cards/" + card_id + "/answer", body, "203.0.113.9");
	if (!type.empty()) r.headers.emplace_back("content-type", type);
	return r;
}

ServerRequest signed_get(const std::string& path, const std::string& token) {
	auto r = request("GET", path);
	r.headers.emplace_back("x-concordia-site-id", "site-a");
	r.headers.emplace_back("authorization", "Bearer " + token);
	return r;
}

} // namespace

LAPILLI_TEST("回答の写し: 渡す前は置き換え、前の答えの受け取りは新しい答えに付かない。ack はその拠点の分だけ") {
	auto repo = fresh_answers();
	int next = 0;
	auto id = [&next] { return "ans-" + std::to_string(++next); };
	const auto a1 = repo.put("card-1", "site-a", "c1", "進めて", "user-a", kNow, id);
	const auto a2 = repo.put("card-1", "site-a", "c1", "やっぱり止めて", "user-a", kNow + 1, id);
	LAPILLI_CHECK(a1.answer_id != a2.answer_id);
	LAPILLI_CHECK_EQ(repo.put("card-1", "site-a", "c1", "やっぱり止めて", "user-a", kNow + 1, id).answer_id, a2.answer_id);	//同じ答えの送り直し
	//前の答えを取りに来ていた拠点が、後から受け取りを知らせてくる
	LAPILLI_CHECK_EQ(repo.ack("site-a", {a1.answer_id}, kNow + 2), std::size_t{0});
	auto pending = repo.pending("site-a");
	LAPILLI_CHECK_EQ(pending.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(pending[0].answer, std::string("やっぱり止めて"));
	LAPILLI_CHECK_EQ(repo.ack("site-b", {a2.answer_id}, kNow + 2), std::size_t{0});
	LAPILLI_CHECK_EQ(repo.ack("site-a", {a2.answer_id, "unknown"}, kNow + 2), std::size_t{1});
	LAPILLI_CHECK(repo.pending("site-a").empty());
	//渡した後に答え直すと新しい回答になる
	const auto a3 = repo.put("card-1", "site-a", "c1", "もう一度", "user-a", kNow + 3, id);
	LAPILLI_CHECK(a3.answer_id != a2.answer_id);
	LAPILLI_CHECK_EQ(repo.pending("site-a").size(), std::size_t{1});
}

LAPILLI_TEST("カードへの回答: 持ち主本人だけが Nexus のカードに答え、Nexus は自分の拠点の分を取って ack する") {
	Fixture f;
	auto deps = f.deps();
	http::handle_nexus(deps, signed_post("/v1/nexus/cards", cards(false, {card("c1")}), f.token), viewer(std::nullopt, false));
	const auto opened = f.card_repo.find_by_source("nexus-judgment:site-a", "c1");
	LAPILLI_CHECK(opened.has_value());
	const std::string id = opened->id;
	const std::string body = R"({"answer":"  マージしてよい  "})";
	//持ち主でない人・管理者・名乗りの無い人は断る
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, answer_post(id, body), viewer(std::string("user-b"), false))->status, 403);
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, answer_post(id, body), viewer(std::nullopt, true))->status, 403);
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, answer_post(id, body, ""), viewer(std::string("user-a"), false))->status, 415);
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, answer_post(id, R"({"answer":"  "})"), viewer(std::string("user-a"), false))->status, 400);
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, answer_post(id, R"({"answer":"x","y":1})"), viewer(std::string("user-a"), false))->status, 400);
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, answer_post("nope", body), viewer(std::string("user-a"), false))->status, 404);
	auto get = request("GET", "/v1/control/cards/" + id + "/answer");
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, get, viewer(std::string("user-a"), false))->status, 405);
	LAPILLI_CHECK(!http::handle_card_answer(deps, request("GET", "/v1/control/cards"), viewer(std::string("user-a"), false)).has_value());
	const auto ok = http::handle_card_answer(deps, answer_post(id, body, "Application/JSON; charset=utf-8"), viewer(std::string("user-a"), false));
	LAPILLI_CHECK_EQ(ok->status, 201);
	//Nexus が取りに来る
	LAPILLI_CHECK_EQ(http::handle_nexus(deps, request("GET", "/v1/nexus/answers"), viewer(std::nullopt, true))->status, 401);
	const auto pending = body_of(*http::handle_nexus(deps, signed_get("/v1/nexus/answers", f.token), viewer(std::nullopt, false)));
	LAPILLI_CHECK_EQ(pending["answers"].size(), std::size_t{1});
	LAPILLI_CHECK_EQ(pending["answers"][0]["cardId"].get<std::string>(), std::string("c1"));
	LAPILLI_CHECK_EQ(pending["answers"][0]["answer"].get<std::string>(), std::string("マージしてよい"));
	LAPILLI_CHECK_EQ(pending["answers"][0]["answeredBy"].get<std::string>(), std::string("user-a"));
	const std::string answer_id = pending["answers"][0]["answerId"].get<std::string>();
	LAPILLI_CHECK_EQ(http::handle_nexus(deps, signed_post("/v1/nexus/answers/ack", R"({"answerIds":"x"})", f.token), viewer(std::nullopt, false))->status, 400);
	const auto acked = body_of(*http::handle_nexus(deps, signed_post("/v1/nexus/answers/ack", R"({"answerIds":[")" + answer_id + R"("]})", f.token),
		viewer(std::nullopt, false)));
	LAPILLI_CHECK_EQ(acked["acked"].get<int>(), 1);
	LAPILLI_CHECK(body_of(*http::handle_nexus(deps, signed_get("/v1/nexus/answers", f.token), viewer(std::nullopt, false)))["answers"].empty());
	//カードは Cc からは閉じない (Nexus の報告で閉じる)
	LAPILLI_CHECK(f.card_repo.find(id)->state == control_cards::CardState::open);
	//閉じたカード・Nexus 以外のカード・対応の無い拠点のカードには答えられない
	http::handle_nexus(deps, signed_post("/v1/nexus/cards", cards(true, {}), f.token), viewer(std::nullopt, false));
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, answer_post(id, body), viewer(std::string("user-a"), false))->status, 409);
	nexus::sync_cards(f.card_repo, "site-z", "nexus-site:site-z", parsed_cards(cards(false, {card("z1")})), kNow, [] { return std::string("card-z"); });
	LAPILLI_CHECK_EQ(http::handle_card_answer(deps, answer_post("card-z", body), viewer(std::string("nexus-site:site-z"), false))->status, 403);
}
