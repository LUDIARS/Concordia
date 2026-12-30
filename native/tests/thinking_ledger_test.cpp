// Domain: delegated-thinking
// 考える仕事の台帳 (spec/feature/delegated-thinking.md)。環境のワーカーと Nexus の役は、口を直に呼んで代わりをする。AI は呼ばない。
#include "settings_support.hpp"
#include "thinking/ledger.hpp"
#include "thinking/package.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <memory>
#include <utility>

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
	thinking::Budget* budget = nullptr;
	std::unique_ptr<thinking::Ledger> ledger;

	World() { restart(); }
	void restart() {
		thinking::Ledger::Options options;
		options.clock = {[this] { return now; }, [this] { return uuid(++ids); }};
		options.open = [this] { return open; };
		options.log = [this](const std::string& text) { logs.push_back(text); };
		options.budget = budget;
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

//通す・断るを試験が決める予算
struct FakeBudget : thinking::Budget {
	std::optional<std::string> refused;	//頼む前から分かっている理由
	std::string over;	//予約で断る理由
	std::vector<std::string> calls;
	std::optional<std::string> refusal() override { return refused; }
	Json estimate(const thinking::Work& work) const override { return Json{{"tokens", work.max_tokens}}; }
	thinking::Hold reserve(const std::string& feature, const Json& estimate, std::int64_t ttl_ms) override {
		calls.push_back("reserve " + feature + " " + estimate.dump() + " " + std::to_string(ttl_ms / kMinute));
		return over.empty() ? thinking::Hold{"hold-1", ""} : thinking::Hold{"", over};
	}
	void settle(const std::string& id, const std::string& model, const Json& usage) override { calls.push_back("settle " + id + " " + model + " " + usage.dump()); }
	void release(const std::string& id) override { calls.push_back("release " + id); }
	std::vector<std::string> taken() { return std::exchange(calls, {}); }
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

LAPILLI_TEST("頼んだ側がやめた仕事は渡さず、始まっていれば答えを受け取らない") {
	World w;
	w.ledger->cancel("knowledge-search", "1");	//無い仕事なら何もしない
	(void)w.ledger->ask(question());
	w.ledger->cancel("knowledge-search", "1");
	LAPILLI_CHECK(w.take(claim('a')).is_null() && w.row().at("reason") == Json("cancelled") && w.row().at("input").is_null());
	(void)w.ledger->ask(question());
	const auto work = w.take(claim('b'));
	w.ledger->cancel("knowledge-search", "1");
	LAPILLI_CHECK_EQ(error_of(w.call("beat", claim('b'), Json{{"id", work.at("id")}})), std::string("409 work_ended"));
	LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('b'))), std::string("409 work_ended"));
	LAPILLI_CHECK(!w.ledger->ask(question()) && !w.take(claim('c')).is_null());	//頼み直せば新しい仕事
}

LAPILLI_TEST("待っている理由を、環境が無い・空きを待つ・考えている・知らせが途切れたに分けて見せる") {
	World w;
	const auto notice = [&] { return w.ledger->waiting_notice("knowledge-search", "1"); };
	LAPILLI_CHECK(w.ledger->delegated() && notice().empty());
	(void)w.ledger->ask(question());
	LAPILLI_CHECK_EQ(notice(), std::string("考える環境の空きを待っています。"));
	w.open = false;
	LAPILLI_CHECK_EQ(notice(), std::string("考える仕事を受ける環境がつながるのを待っています。"));
	const auto work = w.take(claim('a'));
	LAPILLI_CHECK_EQ(notice(), std::string("環境の AI が考えています。"));
	w.now += 3 * kMinute;
	LAPILLI_CHECK_EQ(notice(), std::string("考えている環境からの知らせが途切れています。答えを待っています。"));
	LAPILLI_CHECK_EQ(w.finish(work, claim('a')).status, 200);
	LAPILLI_CHECK(notice().empty());
}

LAPILLI_TEST("費用は環境に渡す直前に予約し、返った使用量で精算する。通らなければ渡さずに予算の理由を返す") {
	World w;
	FakeBudget budget;
	w.budget = &budget;
	w.restart();
	using Calls = std::vector<std::string>;
	(void)w.ledger->ask(question());
	LAPILLI_CHECK(budget.taken().empty());	//待っている間は予約しない
	auto work = w.take(claim('a'));
	LAPILLI_CHECK(budget.taken() == (Calls{R"(reserve knowledge-search {"tokens":16000} 12)"}));
	LAPILLI_CHECK(w.take(claim('a')) == work && budget.taken().empty());	//聞き直しでは予約し直さない
	LAPILLI_CHECK_EQ(w.finish(work, claim('a')).status, 200);
	LAPILLI_CHECK(budget.taken() == (Calls{R"(settle hold-1 claude-sonnet-5-5 {"input_tokens":10,"output_tokens":2})"}));
	LAPILLI_CHECK(w.ledger->ask(question()).value().ok());

	//始められなかった仕事の分は戻す。取り消した仕事でも、使った分は数える
	(void)w.ledger->ask(question());
	work = w.take(claim('b'));
	(void)w.finish(work, claim('b'), Json{{"outcome", "unavailable"}, {"model", ""}, {"usage", nullptr}, {"reason", "no_login"}});
	LAPILLI_CHECK(budget.taken().back() == "release hold-1" && w.ledger->ask(question()).value().blocked());
	(void)w.ledger->ask(question());
	work = w.take(claim('c'));
	w.ledger->cancel("knowledge-search", "1");
	(void)w.finish(work, claim('c'));
	LAPILLI_CHECK(budget.taken().back().starts_with("settle hold-1"));

	budget.over = "org_tier";
	(void)w.ledger->ask(question());
	(void)w.ledger->ask(question("2"));
	LAPILLI_CHECK(w.take(claim('d')).is_null() && budget.taken().size() == 2);
	w.restart();
	const auto refused = w.ledger->ask(question()).value();
	LAPILLI_CHECK(refused.outcome == Outcome::BudgetRefused && refused.reason == "org_tier" && refused.blocked());
	budget.refused = "stopped";
	LAPILLI_CHECK_EQ(w.ledger->ask(question("3")).value().reason, std::string("stopped"));
	LAPILLI_CHECK(budget.taken().empty());
	//環境は、予算の理由を騙れない
	budget = {};
	(void)w.ledger->ask(question("4"));
	work = w.take(claim('e'));
	LAPILLI_CHECK_EQ(error_of(w.finish(work, claim('e'), Json{{"outcome", "budget"}})), std::string("400 invalid_outcome"));
}

LAPILLI_TEST("環境で読む仕事は、その種類を読めると言った環境だけに渡し、費用もモデルも見ない") {
	World w;
	FakeBudget budget;
	budget.refused = "stopped";	//AI を止めていても読める
	w.budget = &budget;
	w.restart();
	const thinking::ReadWork work{"daily_goal_git", "g:1", "git-log", Json{{"repo", "/w/cc"}}, 30'000, 5 * kMinute};
	LAPILLI_CHECK(!w.ledger->read(work) && !w.ledger->read(work));
	LAPILLI_CHECK(w.take(claim('a')).is_null() && w.take(claim('a'), Json{{"reads", Json::array()}}).is_null() && w.take(claim('a'), Json{{"reads", Json::array({"notion"})}}).is_null());
	const auto offered = w.take(claim('a'), Json{{"reads", Json::array({"notion", "git-log"})}});
	LAPILLI_CHECK_EQ(offered.at("read").get<std::string>(), std::string("git-log"));
	const auto input = lapilli::json::parse(lapilli::crypto::base64_decode(w.call("part", claim('a'), Json{{"id", offered.at("id")}, {"part", 0}}).body.at("base64").get<std::string>()).value());
	LAPILLI_CHECK(input == (Json{{"contract", "cc-thinking/1"}, {"read", "git-log"}, {"params", Json{{"repo", "/w/cc"}}}, {"timeoutMs", 30'000}}));
	LAPILLI_CHECK_EQ(w.finish(offered, claim('a'), Json{{"model", ""}, {"usage", nullptr}, {"text", R"({"log":"x"})"}}).status, 200);
	const auto reply = w.ledger->read(work).value();
	LAPILLI_CHECK(reply.ok() && reply.json.value().at("log") == Json("x") && budget.taken().empty());
	w.open = false;
	LAPILLI_CHECK(w.ledger->read(work).value().closed());
	//委託が切なら、頼まずに理由を返す
	thinking::OffDesk off;
	const auto refused = off.read(work).value();
	LAPILLI_CHECK(!off.delegated() && refused.blocked() && !refused.closed() && off.ask({}).value().reason == "disabled");
	LAPILLI_CHECK(thinking::unavailable_notice(&off).find("CONCORDIA_DELEGATED_THINKING") != std::string::npos && thinking::unavailable_notice(&off) == thinking::unavailable_notice(nullptr));
}
