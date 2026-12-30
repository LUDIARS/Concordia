// Domain: delegated-thinking
// 考える仕事の台帳 (spec/feature/delegated-thinking.md)。環境のワーカーと Nexus の役は、口を直に呼んで代わりをする。AI は呼ばない。
#include "settings_support.hpp"
#include "thinking/ledger.hpp"
#include "thinking/package.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <memory>

using namespace concordia;
using namespace concordia::test;
using thinking::Outcome;

namespace {

constexpr std::int64_t kMinute = 60'000;
const std::string kWorker = "concordia_worker_a";

std::string uuid(int n) { return "00000000-0000-4000-8000-" + std::string(12 - std::to_string(n).size(), '0') + std::to_string(n); }
std::string claim(char fill) { return std::string(43, fill); }

thinking::Work question(const std::string& key = "1") {
	thinking::Work out;
	out.feature = "knowledge-search";
	out.key = key;
	out.prompt = "問い";
	return out;
}

struct World {
	TempDb files;
	std::int64_t now = 1'798'600'000'000;
	int ids = 0;
	bool open = true;
	std::vector<std::string> logs;
	std::unique_ptr<thinking::Ledger> ledger;

	World() { restart(); }
	void restart() {
		thinking::Ledger::Options options;
		options.clock = {[this] { return now; }, [this] { return uuid(++ids); }};
		options.open = [this] { return open; };
		options.log = [this](const std::string& text) { logs.push_back(text); };
		ledger.reset();
		ledger = std::make_unique<thinking::Ledger>(files.open(), std::move(options));
	}
	thinking::Answer call(const std::string& op, const std::string& key, Json more = Json::object(), const std::string& worker = kWorker) {
		more["op"] = op;
		more["claim"] = key;
		return ledger->answer(worker, more);
	}
	Json take(const std::string& key, const Json& more = Json::object()) {
		const auto out = call("next", key, more);
		LAPILLI_CHECK_EQ(out.status, 200);
		return out.body.at("work");
	}
	thinking::Answer finish(const Json& work, const std::string& key, const Json& more = Json::object()) {
		Json result{{"outcome", "answered"}, {"model", "claude-sonnet-5-5"}, {"text", "答え"}, {"usage", Json{{"input_tokens", 10}, {"output_tokens", 2}}}};
		result.update(more);
		return call("finish", key, Json{{"id", work.at("id")}, {"inputSha256", work.at("inputSha256")}, {"result", std::move(result)}});
	}
	Json row() {
		org::Store store(files.open(), {"n"});
		return *store.read([](org::Tx& tx) { return tx.first("SELECT state,input,reply,usage,model,reason FROM thinking_works ORDER BY rowid DESC LIMIT 1"); });
	}
};

std::string error_of(const thinking::Answer& answer) { return std::to_string(answer.status) + " " + answer.body.value("error", std::string()); }

} // namespace

LAPILLI_TEST("頼んだ仕事を 1 つの環境が受け、答えは 1 度だけ頼んだ側に渡る。渡した後は本文を残さない") {
	World w;
	LAPILLI_CHECK(!w.ledger->ask(question()) && !w.ledger->ask(question()));
	const auto work = w.take(claim('a'));
	LAPILLI_CHECK_EQ(work.at("parts").get<int>(), 1);
	LAPILLI_CHECK(w.take(claim('b')).is_null());	//同じ仕事は 2 つに渡らない
	LAPILLI_CHECK(w.take(claim('a')) == work);	//返事を失った聞き直し
	const auto input = lapilli::crypto::base64_decode(w.call("part", claim('a'), Json{{"id", work.at("id")}, {"part", 0}}).body.at("base64").get<std::string>()).value();
	LAPILLI_CHECK_EQ(lapilli::crypto::sha256_hex(input), work.at("inputSha256").get<std::string>());
	LAPILLI_CHECK_EQ(lapilli::json::parse(input).at("prompt").get<std::string>(), std::string("問い"));
	LAPILLI_CHECK_EQ(w.call("beat", claim('a'), Json{{"id", work.at("id")}}).status, 200);
	LAPILLI_CHECK_EQ(w.finish(work, claim('a')).body.at("result").get<std::string>(), std::string("accepted"));
	w.restart();	//答えは、管制を上げ直しても残る
	const auto reply = w.ledger->ask(question()).value();
	LAPILLI_CHECK(reply.ok() && reply.text == "答え" && reply.model == "claude-sonnet-5-5" && !reply.json);
	const auto row = w.row();
	LAPILLI_CHECK(row.at("state") == Json("closed") && row.at("input").is_null() && row.at("reply").is_null() && row.at("usage").get<std::string>().find("input_tokens") != std::string::npos);
	LAPILLI_CHECK_EQ(w.finish(work, claim('a')).body.at("result").get<std::string>(), std::string("duplicate"));
	LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('a'), Json{{"text", "別の答え"}})), std::string("409 result_conflict"));
	LAPILLI_CHECK_EQ(error_of(w.call("next", claim('a'))), std::string("409 claim_used"));
	LAPILLI_CHECK(!w.ledger->ask(question()));	//受け取った後は、新しい仕事
	LAPILLI_CHECK(!w.take(claim('c')).is_null());
}

LAPILLI_TEST("鍵・環境・番号・入力が違えば断り、決めた形でない答えは受けない") {
	World w;
	auto asked = question();
	asked.schema = Json{{"type", "object"}};
	(void)w.ledger->ask(asked);
	LAPILLI_CHECK_EQ(error_of(w.call("next", "short")), std::string("400 invalid_claim"));
	const auto work = w.take(claim('a'));
	const Json id{{"id", work.at("id")}};
	LAPILLI_CHECK_EQ(error_of(w.call("beat", claim('b'), id)), std::string("404 work_not_found"));
	LAPILLI_CHECK_EQ(error_of(w.call("beat", claim('a'), id, "concordia_worker_b")), std::string("404 work_not_found"));
	LAPILLI_CHECK_EQ(error_of(w.call("next", claim('a'), Json::object(), "concordia_worker_b")), std::string("409 claim_used"));
	LAPILLI_CHECK_EQ(error_of(w.call("launch", claim('a'), id)), std::string("400 invalid_op"));
	for (const auto& bad : {Json(1), Json(-1), Json("0"), Json(nullptr)}) LAPILLI_CHECK_EQ(error_of(w.call("part", claim('a'), Json{{"id", work.at("id")}, {"part", bad}})), std::string("400 invalid_part"));
	auto other = work;
	other["inputSha256"] = std::string(64, '0');
	LAPILLI_CHECK_EQ(error_of(w.finish(other, claim('a'))), std::string("409 input_mismatch"));
	LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('a'), Json{{"outcome", "no_key"}})), std::string("400 invalid_outcome"));
	for (const char* model : {"", "sonnet", "claude-3-latest", "x y 1"}) LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('a'), Json{{"model", model}})), std::string("400 invalid_model"));
	LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('a'), Json{{"usage", Json{{"input_tokens", -1}, {"output_tokens", 1}}}})), std::string("400 invalid_usage"));
	LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('a'), Json{{"pages", Json::array({Json{{"title", "x"}}})}})), std::string("400 invalid_pages"));
	LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('a'), Json{{"text", std::string(thinking::kMaxReplyBytes, 'a')}, {"pages", nullptr}})), std::string("200 "));	//形が無いので失敗として受け、本文は残さない
	const auto reply = w.ledger->ask(asked).value();
	LAPILLI_CHECK(reply.outcome == Outcome::Failed && reply.reason == "invalid_json" && reply.text.empty());
}

LAPILLI_TEST("形のある答えは JSON で渡り、断り・使えない・大きすぎるは分けて返る") {
	World w;
	const auto settle = [&](const std::string& key, char mark, const Json& result, bool structured = false) {
		auto asked = question(key);
		if (structured) asked.schema = Json{{"type", "object"}};
		(void)w.ledger->ask(asked);
		LAPILLI_CHECK_EQ(w.finish(w.take(claim(mark)), claim(mark), result).status, 200);
		return w.ledger->ask(asked).value();
	};
	LAPILLI_CHECK_EQ(settle("a", 'a', Json{{"text", R"({"x":1})"}, {"pages", Json::array({Json{{"url", "https://a.example/"}, {"title", "題"}, {"text", "本文"}}})}}, true).json.value().at("x").get<int>(), 1);
	const auto refused = settle("b", 'b', Json{{"outcome", "refused"}, {"reason", "refusal"}});
	LAPILLI_CHECK(refused.outcome == Outcome::ModelRefused && !refused.blocked());
	const auto unavailable = settle("c", 'c', Json{{"outcome", "unavailable"}, {"reason", "鍵は sk-…"}, {"model", ""}, {"usage", nullptr}});
	LAPILLI_CHECK(unavailable.blocked() && unavailable.reason == "unspecified");	//文は残さない
	(void)w.ledger->ask(question("d"));
	LAPILLI_CHECK_EQ(error_of(w.finish(w.take(claim('d')), claim('d'), Json{{"text", std::string(thinking::kMaxReplyBytes, 'a')}})), std::string("413 result_too_large"));
}

LAPILLI_TEST("始まらなければ期限で、返事が無ければ上限の後に終える。別の環境へ渡し直さない") {
	World w;
	auto asked = question();
	asked.wait_ms = 10 * kMinute;
	(void)w.ledger->ask(asked);
	w.now += 10 * kMinute;
	LAPILLI_CHECK(w.take(claim('a')).is_null());
	LAPILLI_CHECK_EQ(w.ledger->ask(asked).value().reason, std::string("expired"));

	(void)w.ledger->ask(asked);
	const auto work = w.take(claim('b'));
	w.now += 6 * kMinute;	//仕事の上限 2 分と、待つ 5 分のうち
	LAPILLI_CHECK(!w.ledger->ask(asked) && w.take(claim('c')).is_null());
	LAPILLI_CHECK_EQ(w.ledger->view().at("overdue").get<int>(), 1);
	w.now += 2 * kMinute;
	LAPILLI_CHECK_EQ(error_of(w.call("beat", claim('b'), Json{{"id", work.at("id")}})), std::string("409 work_ended"));
	LAPILLI_CHECK_EQ(w.ledger->ask(asked).value().reason, std::string("unknown"));
	LAPILLI_CHECK_EQ(w.logs.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('b'))), std::string("409 work_ended"));
}

LAPILLI_TEST("Web と画像の要る仕事は、できると言った環境だけに渡す") {
	World w;
	auto web = question("web");
	web.web_search_uses = 1;
	auto image = question("image");
	image.images = {{"image/png", "AAAA"}};
	image.prompt = std::string(thinking::kPartBytes, 'x');
	(void)w.ledger->ask(web);
	(void)w.ledger->ask(image);
	LAPILLI_CHECK(w.take(claim('a')).is_null());
	const auto work = w.take(claim('a'), Json{{"images", true}});
	LAPILLI_CHECK_EQ(work.at("parts").get<int>(), 2);
	std::string input;
	for (int i = 0; i < 2; ++i) input += lapilli::crypto::base64_decode(w.call("part", claim('a'), Json{{"id", work.at("id")}, {"part", i}}).body.at("base64").get<std::string>()).value();
	LAPILLI_CHECK_EQ(lapilli::crypto::sha256_hex(input), work.at("inputSha256").get<std::string>());
	LAPILLI_CHECK_EQ(w.take(claim('b'), Json{{"web", true}}).at("feature").get<std::string>(), std::string("knowledge-search"));
}

LAPILLI_TEST("受ける環境が無ければすぐ断り、見に来なくなった仕事は本文を消して終える") {
	World w;
	w.open = false;
	const auto closed = w.ledger->ask(question()).value();
	LAPILLI_CHECK(closed.outcome == Outcome::Unavailable && closed.blocked());
	LAPILLI_CHECK_EQ(thinking::unavailable_notice(w.ledger.get()), closed.notice());
	w.open = true;
	(void)w.ledger->ask(question("old"));
	w.now += 90 * kMinute;
	w.restart();
	(void)w.ledger->ask(question("new"));	//上げ直した直後は消さない
	LAPILLI_CHECK_EQ(w.ledger->view().at("waiting").get<int>(), 2);
	w.now += 61 * kMinute;
	(void)w.ledger->ask(question("new"));
	(void)w.ledger->ask(question("newer"));
	LAPILLI_CHECK_EQ(w.ledger->view().at("waiting").get<int>(), 2);
}
