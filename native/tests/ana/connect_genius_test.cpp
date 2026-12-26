// Domain: ana-engine
// Genius の参考意見 (要求の形・棄権・矛盾・停止)。偽の HTTP で Excubitor と Genius の両方を答える
#include "ana/connect/genius_advice.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::ana;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;

namespace {

Json card(const std::string& id, double score, const std::string& judgment, const std::string& domain = "workflow") {
	return Json{{"id", id}, {"score", score}, {"situation", "状況"}, {"judgment", judgment}, {"domain", domain}, {"tags", Json::array()}};
}
Json cards(std::initializer_list<Json> list) { return Json{{"cards", Json(std::vector<Json>(list))}, {"tookMs", 3}}; }

struct Setup {
	std::string declared = "http://127.0.0.1:4100/";
	std::string topology = "http://127.0.0.1:4200";
	int health = 200;
	int query = 200;
	std::string body = lapilli::json::stringify(cards({card("c-1", 0.9, "先に試験を通す")}));
	std::int64_t clock = 0;
	std::int64_t discovery_cost = 0;	//Excubitor の応答にかかる時間
	bool down = false;
	std::vector<ClientRequest> seen;

	ClientResponse answer(const ClientRequest& request) {
		seen.push_back(request);
		ClientResponse out;
		out.status = 200;
		if (request.url.ends_with("/api/v1/services/genius")) {
			clock += discovery_cost;
			out.body = lapilli::json::stringify(Json{{"code", "genius"}, {"catalog_snapshot", {{"provides", {{"GENIUS_URL", declared}}}}}});
		} else if (request.url.ends_with("/api/v1/topology")) {
			out.body = lapilli::json::stringify(Json{{"env", {{"GENIUS_URL", topology}}}});
		} else {
			if (down) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "http://127.0.0.1:4100 refused");
			const bool searching = request.method == "POST";
			out.status = searching ? query : health;
			if (searching) out.body = body;
		}
		return out;
	}
	AdviceResult ask(const AdviceQuestion& question = {AdviceCategory::parttimer, "公開を許可", "対象の版が決まった"}) {
		const auto fetch = [this](const ClientRequest& request) { return answer(request); };
		const excubitor::ExcubitorClient excubitor("http://127.0.0.1:17332", 1000, fetch);
		const GeniusAdvisor advisor({&excubitor, fetch, [this] { return clock; }, [] { return std::int64_t{1000}; }, kAdviceScoreMin});
		return advisor.ask(question);
	}
	NoAdviceReason refusal() {
		const auto out = ask();
		LAPILLI_CHECK(!out.has_value());
		LAPILLI_CHECK(!out.error().detail.empty());
		LAPILLI_CHECK(out.error().detail.find("127.0.0.1") == std::string::npos);
		return out.error().reason;
	}
};

NoAdviceReason read_refusal(const Json& response) {
	const auto out = read_advice(response, kAdviceScoreMin, 0);
	LAPILLI_CHECK(!out.has_value());
	return out.error().reason;
}

} // namespace

LAPILLI_TEST("a close precedent becomes advice with its sources") {
	Setup s;
	s.body = lapilli::json::stringify(cards({card("c-1", 0.7, "後で"), card("c-2", 0.9, "先に試験を通す"), card("c-3", 0.2, "遠い")}));
	const auto out = s.ask();
	LAPILLI_CHECK(out.has_value());
	LAPILLI_CHECK(out->stance == AdviceStance::has_precedent);
	LAPILLI_CHECK_EQ(out->summary, std::string("先に試験を通す"));
	LAPILLI_CHECK(out->basis_refs == std::vector<std::string>({"c-2", "c-1"}));
	LAPILLI_CHECK_EQ(out->observed_at, std::int64_t{1000});
}

LAPILLI_TEST("the query carries the question only") {
	Setup s;
	LAPILLI_CHECK(s.ask().has_value());
	const auto& request = s.seen.back();
	LAPILLI_CHECK_EQ(request.url, std::string("http://127.0.0.1:4100/api/clone/query"));
	LAPILLI_CHECK(request.redirect == lapilli::http::RedirectMode::error);
	LAPILLI_CHECK_EQ(request.timeout.count(), kGeniusSearchBudgetMs);
	const auto sent = lapilli::json::parse(request.body);
	LAPILLI_CHECK(sent == Json({{"text", "[パートタイマー] 公開を許可\n理由: 対象の版が決まった"}, {"categories", {"workflow", "delegation"}}, {"k", 8}}));
}

LAPILLI_TEST("a question that looks like it holds a secret is not sent") {
	Setup s;
	const auto out = s.ask({AdviceCategory::task, "再送する", "token=abcdefghijklmnop0123456789 が切れた"});
	LAPILLI_CHECK(!out.has_value() && out.error().reason == NoAdviceReason::not_sendable);
	LAPILLI_CHECK(!s.ask({AdviceCategory::task, "", "理由"}).has_value());
	LAPILLI_CHECK(s.seen.empty());
}

LAPILLI_TEST("the declared address must be a loopback http address") {
	Setup s;
	for (const auto* url : {"", "https://127.0.0.1:4100", "http://genius.example.com", "http://127.0.0.1.example.com",
			 "http://u:p@127.0.0.1:4100", "file:///x"}) {
		s.declared = url;
		s.seen.clear();
		LAPILLI_CHECK(s.refusal() == NoAdviceReason::unavailable);
		LAPILLI_CHECK_EQ(s.seen.size(), std::size_t{1});
	}
	s.declared = "http://127.0.0.1:${GENIUS_PORT}";
	LAPILLI_CHECK(s.ask().has_value());
	LAPILLI_CHECK(s.seen.back().url.starts_with("http://127.0.0.1:4200/"));
}

LAPILLI_TEST("a stopped or slow Genius gives no advice") {
	Setup s;
	s.down = true;
	LAPILLI_CHECK(s.refusal() == NoAdviceReason::unavailable);
	s = Setup{};
	s.health = 503;
	LAPILLI_CHECK(s.refusal() == NoAdviceReason::unavailable);
	s = Setup{};
	s.query = 400;
	LAPILLI_CHECK(s.refusal() == NoAdviceReason::unavailable);
	s = Setup{};
	s.discovery_cost = kGeniusDiscoveryBudgetMs;
	LAPILLI_CHECK(s.refusal() == NoAdviceReason::unavailable);
	LAPILLI_CHECK_EQ(s.seen.size(), std::size_t{1});
	s = Setup{};
	s.body = "<html>";
	LAPILLI_CHECK(s.refusal() == NoAdviceReason::unreadable);
	const auto unset = GeniusAdvisor({}).ask({AdviceCategory::task, "a", "b"});
	LAPILLI_CHECK(!unset.has_value() && unset.error().reason == NoAdviceReason::unavailable);
}

LAPILLI_TEST("abstention, contradiction and broken answers stay apart") {
	LAPILLI_CHECK(read_refusal(cards({})) == NoAdviceReason::no_precedent);
	LAPILLI_CHECK(read_refusal(cards({card("c-1", 0.5, "遠い")})) == NoAdviceReason::no_precedent);
	LAPILLI_CHECK(read_refusal(cards({card("c-1", 0.9, "進める"), card("c-2", 0.8, "人に聞く", "人間判断")})) == NoAdviceReason::contradictory);
	LAPILLI_CHECK(read_refusal(cards({card("c-1", 0.9, "進める"), card("c-1", 0.8, "やめる")})) == NoAdviceReason::contradictory);
	LAPILLI_CHECK(read_refusal(Json::object()) == NoAdviceReason::unreadable);
	LAPILLI_CHECK(read_refusal(Json::array()) == NoAdviceReason::unreadable);
	LAPILLI_CHECK(read_refusal(cards({Json{{"id", 1}}})) == NoAdviceReason::unreadable);
}

LAPILLI_TEST("precedents that point to a person say so") {
	auto tagged = card("c-1", 0.9, "担当に確かめる");
	tagged["tags"] = Json::array({"Human-Approval"});
	const auto out = read_advice(cards({tagged, card("c-2", 0.8, "権限を見る", "権限判断")}), kAdviceScoreMin, 0);
	LAPILLI_CHECK(out.has_value() && out->stance == AdviceStance::suggests_person);
}

LAPILLI_TEST("the score floor falls back when the setting is out of range") {
	const auto with = [](std::optional<std::string> value) { return advice_score_min([value](const char*) { return value; }); };
	LAPILLI_CHECK_EQ(with("0.8"), 0.8);
	LAPILLI_CHECK_EQ(with(std::nullopt), kAdviceScoreMin);
	for (const auto* value : {"1.5", "-1", "x", ""}) LAPILLI_CHECK_EQ(with(value), kAdviceScoreMin);
}
