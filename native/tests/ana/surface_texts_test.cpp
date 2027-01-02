// Domain: ana-engine
// 実行の 1 行、判断の 1 行、カードの文の全文。画面 (views.cpp) とカード (cards.cpp) の出す物を、fixtures/surface-texts.txt と 1 文字ずつ比べる。
// 文を作る所 (rows.cpp、explain.cpp) は、画面、カード、窓の無い試作が共通に使う。そこの誤りは、互いを比べても見つからないので、ここで見る。
#include "ana/surface/views.hpp"
#include "ana/surface_bench.hpp"

#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;

namespace {

const Person kOwner{"owner-1", true};

//毎回変わる ID とダイジェストを、出てきた順の番号にする
std::string with_plain_ids(const std::string& text) {
	static const std::regex made(R"(([a-z]+)-[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}|\b[0-9a-f]{64}\b)");
	std::map<std::string, std::string> names;
	std::map<std::string, int> counts;
	std::string out;
	auto rest = text.cbegin();
	for (std::sregex_iterator it(text.begin(), text.end(), made), end; it != end; ++it) {
		const auto kind = (*it)[1].matched ? (*it)[1].str() : std::string("digest");
		auto& name = names[it->str()];
		if (name.empty()) name = kind + "-" + std::to_string(++counts[kind]);
		out.append(rest, (*it)[0].first).append(name);
		rest = (*it)[0].second;
	}
	return out.append(rest, text.cend());
}

void add_rows(std::string& out, const char* name, const Json& rows) {
	for (const auto& row : rows) {
		out += std::string("[") + name + "]\n";
		for (const auto& [key, value] : row.items()) out += key + ": " + (value.is_string() ? value.get<std::string>() : value.dump()) + "\n";
	}
}

//1 つの場面の、画面とカードの文の全部
std::string shown(SurfaceBench& b, const std::string& title) {
	std::string out = "# " + title + "\n";
	const auto runs = surface::runs_view(*b.runtime, 50).at("runs");
	add_rows(out, "実行", runs);
	add_rows(out, "答えを待つ判断", surface::decisions_view(*b.runtime, kOwner).at("decisions"));
	for (const auto& run : runs) {
		const auto view = surface::run_view(*b.runtime, run.at("id").get<std::string>()).value();
		add_rows(out, "実行 1 件の画面の判断", view.at("decisions"));
	}
	b.runtime->sync_cards();
	for (const auto& card : b.cards->list_open()) {
		out += "[カード]\n" + card.source_kind + " " + card.source_key + "\n" + card.summary + "\n" + card.human_action.value_or("") + "\n" + card.link.value_or("") + "\n" + card.project.value_or("") + " " +
			(card.card_kind == control_cards::CardKind::human_action ? "human_action" : "human_judgment") + " " + std::to_string(card.raised_at) + "\n";
	}
	return with_plain_ids(out) + "\n";
}

void edit(SurfaceBench& b, const Run& run, const std::function<void(Run&)>& change) {
	b.runtime->read([&](LedgerTx& tx) {
		auto next = ledger::run(tx, run.id).value();
		change(next);
		ledger::save(tx, next);
	});
}

//登録を飛ばして、読むだけの段から始まる流れ
Run start_reading(SurfaceBench& b) {
	auto flow = fixture("flow-record-build");
	flow["flow"] = "read-only";
	flow["initial"] = "verify";
	flow["states"].erase(0);
	flow["criteria"].erase(0);
	std::erase_if(flow["states"].get_ref<Json::array_t&>(), [](const Json& s) { return s["id"].get<std::string>().starts_with("register"); });
	flow["states"][0]["stalledAfterMs"] = 60000;
	b.provider->answer = nullptr;	//受け付けたまま終わらない
	b.runtime->engine().add_flow(parse_flow(flow).value());
	auto request = b.request("record-build");
	request.flow = "read-only";
	return b.runtime->engine().start(request).value().run;
}

std::string all_scenes() {
	std::string out;
	{
		SurfaceBench b;
		b.start("release-check");
		out += shown(b, "サービスに頼まない判断を待っている");
		LAPILLI_CHECK(b.answer(DecisionChoice::deny) == AnswerOutcome::denied);
		out += shown(b, "拒否されて終わった");
	}
	{
		SurfaceBench b;
		auto request = b.request("release-check");
		request.title = "\"引用\" と <b>記号</b> & \\ の入った名前 " + std::string(400, 'x');
		request.basis = b.runtime->basis({"t1", "p1", "task-1"}).value().basis;
		request.criteria = {{"c-1", "confirmed"}};
		const auto run = b.runtime->engine().start(request).value().run;
		b.task_revision = "rev-2-long-name";
		b.runtime->engine().rebase(run.work, b.runtime->basis({"t1", "p1", "task-1"}).value().basis);
		b.runtime->tick();
		b.runtime->read([&](LedgerTx& tx) {
			auto work = ledger::work(tx, run.work).value();
			work.basis->goal = "長い目的 " + std::string(480, 'g');
			ledger::save(tx, work);
			auto decision = ledger::open_decisions(tx).at(0);
			decision.reason = "長い理由 " + std::string(480, 'r');
			ledger::save(tx, decision);
		});
		out += shown(b, "タスクの版が変わって聞き直した。名前、目的、理由が長い");
		b.clock += 90'000'000;
		b.runtime->tick();
		out += shown(b, "期限が切れた");
	}
	{
		SurfaceBench b;
		b.start("ship");
		out += shown(b, "公開先のある判断を待っている");
		LAPILLI_CHECK(b.answer(DecisionChoice::allow) == AnswerOutcome::allowed);
		out += shown(b, "許可されたが、公開を確かめられずに止まった");
	}
	{
		SurfaceBench b;
		const auto run = b.start("record-build");
		out += shown(b, "書込を頼む前の判断を待っている");
		LAPILLI_CHECK(b.answer(DecisionChoice::allow) == AnswerOutcome::allowed);
		b.runtime->tick();
		out += shown(b, "本人の認証が切れて止まった");
		static_cast<void>(b.runtime->engine().pause(run.id, kOwner));
		out += shown(b, "一時停止した");
	}
	{
		SurfaceBench b;
		auto flow = fixture("flow-record-build");
		flow["flow"] = "with-words";
		flow["texts"] = {{"note", "1 行目\n「2 行目」"}};
		flow["states"][0]["with"]["variant"] = {{"text", "note"}};
		const auto parsed = parse_flow(flow);
		LAPILLI_CHECK(parsed.has_value());
		const auto run = b.start("record-build");
		//この宣言は文を受け取らないので、始めずに、台帳の実行へ流れだけを付け替える
		b.runtime->engine().add_flow(*parsed);
		b.runtime->read([&](LedgerTx& tx) { ledger::keep_flow(tx, *parsed); });
		edit(b, run, [&](Run& next) { next.flow = "with-words", next.flow_digest = parsed->digest, next.step.args["seq"] = 8; });	//渡す値は、始めた時の入力と違う事がある
		out += shown(b, "頼む文を持つ流れ");
	}
	{
		SurfaceBench b;
		const auto run = start_reading(b);
		b.runtime->tick();
		out += shown(b, "頼んだ物の終わりを待っている");
		edit(b, run, [&](Run& next) { next.step.lost_at = b.clock, next.visits[next.state] = 3, next.message = "照会に答えが無い"; });
		b.clock += 60001;
		out += shown(b, "予定の時間を過ぎた。結果を見失い、3 周目");
		for (const char* reason : {"publication", "incomplete", "知らない理由"}) {
			edit(b, run, [&](Run& next) { next.status = RunStatus::blocked, next.reason = reason; });
			out += shown(b, std::string("止まった理由: ") + reason);
		}
		out += "# 止まった理由の全部と、次にする事\n";
		for (const char* reason : {"decision", "reauth", "publication", "incomplete", "loop-limit", "pin-lost", "bad-input", "not-allowed", "conflict", "bad-result", "mismatch", "refused", "unconfirmed", "not-accepted", "effect-unresolved"}) {
			edit(b, run, [&](Run& next) { next.reason = reason; });
			const auto row = surface::runs_view(*b.runtime, 50).at("runs").at(0);
			out += std::string(reason) + ": " + row.at("why").get<std::string>() + " / " + row.at("next").get<std::string>() + "\n";
		}
		out += "\n";
		edit(b, run, [&](Run& next) { next.status = RunStatus::cancelling, next.reason.clear(), next.step.entered_at = b.clock; });
		out += shown(b, "取消を確かめている");
	}
	return out;
}

} // namespace

LAPILLI_TEST("画面とカードの文の全文が、置いてある文と 1 文字も違わない") {
	std::ifstream file(std::string(CONCORDIA_ANA_FIXTURE_DIR) + "/surface-texts.txt", std::ios::binary);
	std::ostringstream read;
	read << file.rdbuf();
	const auto want = read.str(), got = all_scenes();
	if (want == got) return;
	std::cout << "--- 今の文 (正しければ fixtures/surface-texts.txt に置く)\n" << got << "--- ここまで\n";
	const auto at = std::ranges::mismatch(want, got).in1 - want.begin();
	const auto line = want.rfind('\n', static_cast<std::size_t>(at)) + 1;
	throw std::runtime_error("違う所: " + got.substr(line, 300));
}
