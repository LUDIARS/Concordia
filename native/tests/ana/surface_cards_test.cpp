// Domain: ana-engine
// 運営エンジンの管制カード: 判断 1 つに 1 枚・答えはリンクだけ・人の対応が要る run・ほかの出所に触れない。
#include "ana/surface/cards.hpp"
#include "ana/surface_bench.hpp"

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;
using control_cards::CardState;
using control_cards::ControlCard;

namespace {

std::vector<ControlCard> open_cards(SurfaceBench& b, const char* kind) {
	b.runtime->sync_cards();
	std::vector<ControlCard> out;
	for (auto& card : b.cards->list_open()) {
		if (card.source_kind == kind) out.push_back(std::move(card));
	}
	return out;
}

} // namespace

LAPILLI_TEST("one card per decision, replaced in place, closed when answered") {
	SurfaceBench b;
	auto request = b.request("release-check");
	request.basis = b.runtime->basis({"t1", "p1", "task-1"}).value().basis;
	request.criteria = {{"c-1", "confirmed"}};
	const auto run = b.runtime->engine().start(request).value().run;
	const auto first = open_cards(b, surface::kDecisionCards);
	LAPILLI_CHECK_EQ(first.size(), std::size_t{1});
	const auto decision = b.decision();
	LAPILLI_CHECK_EQ(first[0].source_key, decision.id);
	LAPILLI_CHECK(first[0].link == "http://cc.test/ana#decision=" + decision.id);
	LAPILLI_CHECK(first[0].card_kind == control_cards::CardKind::human_judgment);

	b.task_revision = "rev-2";
	b.runtime->engine().rebase(run.work, b.runtime->basis({"t1", "p1", "task-1"}).value().basis);
	b.runtime->tick();
	LAPILLI_CHECK_EQ(b.decision().rev, std::int64_t{2});
	const auto second = open_cards(b, surface::kDecisionCards);
	LAPILLI_CHECK_EQ(second.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(second[0].id, first[0].id);
	LAPILLI_CHECK(second[0].human_action->contains("聞き直し 1 回目"));

	LAPILLI_CHECK(b.answer(DecisionChoice::allow) == AnswerOutcome::allowed);
	LAPILLI_CHECK(open_cards(b, surface::kDecisionCards).empty());
	LAPILLI_CHECK(b.cards->find(first[0].id)->state == CardState::closed);
}

LAPILLI_TEST("a decision card explains without raw values") {
	SurfaceBench b;
	b.start("record-build");
	const auto card = open_cards(b, surface::kDecisionCards).at(0);
	const auto text = card.summary + *card.human_action;
	for (const char* part : {"b7 の公開", "ビルド済みの成果物を台帳へ登録する", "登録は取り消せない書込なので", "期限: ", "許可すると、", "これは書込で", "拒否すると、", "画面からだけ"}) {
		LAPILLI_CHECK(text.contains(part));
	}
	//入力の値・ID・ダイジェストは載せない
	const auto decision = b.decision();
	for (const auto& raw : {kBuildCommit, std::string(64, 'a'), decision.id, decision.run, decision.input_hash, decision.idem}) LAPILLI_CHECK(!text.contains(raw));
}

LAPILLI_TEST("runs that need a person become attention cards") {
	SurfaceBench b;
	const auto recorded = b.start("record-build").id;
	LAPILLI_CHECK(open_cards(b, surface::kAttentionCards).empty());	//判断待ちは判断のカードだけ
	LAPILLI_CHECK(b.answer(DecisionChoice::allow) == AnswerOutcome::allowed);
	b.runtime->tick();
	//本人の委譲を出す口が無いので、再認証待ちで止まり、何も送らない
	LAPILLI_CHECK_EQ(b.run(recorded).reason, std::string("reauth"));
	LAPILLI_CHECK(b.provider->executes.empty());
	auto cards = open_cards(b, surface::kAttentionCards);
	LAPILLI_CHECK_EQ(cards.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(cards[0].source_key, recorded);
	LAPILLI_CHECK(cards[0].card_kind == control_cards::CardKind::human_action);
	LAPILLI_CHECK(cards[0].link == "http://cc.test/ana#run=" + recorded);

	const auto shipped = b.start("ship", "s2").id;
	LAPILLI_CHECK(b.answer(DecisionChoice::allow) == AnswerOutcome::allowed);
	LAPILLI_CHECK(b.run(shipped).status == RunStatus::blocked);
	LAPILLI_CHECK_EQ(open_cards(b, surface::kAttentionCards).size(), std::size_t{2});

	LAPILLI_CHECK(b.runtime->engine().cancel(shipped, {"owner-1", true}, "requested").has_value());
	LAPILLI_CHECK(b.runtime->engine().cancel(recorded, {"owner-1", true}, "requested").has_value());
	LAPILLI_CHECK(open_cards(b, surface::kAttentionCards).empty());
}

LAPILLI_TEST("a step past its time is reported as late") {
	SurfaceBench b;
	auto quick = fixture("flow-record-build");
	quick["flow"] = "read-only";
	quick["initial"] = "verify";
	b.provider->answer = nullptr;	//受け付けたまま終わらない
	quick["states"].erase(0);
	quick["criteria"].erase(0);
	std::erase_if(quick["states"].get_ref<Json::array_t&>(), [](const Json& s) { return s["id"].get<std::string>().starts_with("register"); });
	quick["states"][0]["fallback"]["budgetMs"] = 86400000;
	quick["states"][0]["fallback"]["maxProbes"] = 64;
	quick["states"][0]["stalledAfterMs"] = 60000;
	b.runtime->engine().add_flow(parse_flow(quick).value());
	auto request = b.request("record-build", "s3");
	request.flow = "read-only";
	const auto run = b.runtime->engine().start(request).value().run;
	b.runtime->tick();
	LAPILLI_CHECK(open_cards(b, surface::kAttentionCards).empty());
	b.clock += 60001;
	const auto cards = open_cards(b, surface::kAttentionCards);
	LAPILLI_CHECK_EQ(cards.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(cards[0].source_key, run.id);
	LAPILLI_CHECK(cards[0].summary.contains("予定の時間を過ぎても"));
}

LAPILLI_TEST("other sources and discarded cards are left alone") {
	SurfaceBench b;
	control_cards::CardSourceItem other;
	other.source_kind = "ana-decision-notes";	//前置きが同じ別の出所
	other.source_key = "x";
	other.summary = "別の出所";
	b.cards->open("other-1", other, b.clock);
	b.start("release-check");
	LAPILLI_CHECK_EQ(open_cards(b, surface::kDecisionCards).size(), std::size_t{1});
	LAPILLI_CHECK(b.answer(DecisionChoice::deny) == AnswerOutcome::denied);
	LAPILLI_CHECK(open_cards(b, surface::kDecisionCards).empty());
	LAPILLI_CHECK(b.cards->find("other-1")->state == CardState::open);
}
