// Domain: ana-engine
// ワークフローの画面と判断カードの試作が、今の実装と同じカード、同じ本文を出すかを、本物のエンジンを動かしながら比べる。
#include "ana/ledger/ledger.hpp"
#include "ana/surface/board_edges.hpp"
#include "ana/surface/cards.hpp"
#include "ana/surface/views.hpp"
#include "ana/surface_bench.hpp"
#include "control_cards/reminder.hpp"
#include "control_cards/reminder_edges.hpp"
#include "card-reminder.harmony.hpp"
#include "workflow-answer.harmony.hpp"
#include "workflow-board.harmony.hpp"

#include <cstdio>
#include <random>

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;
namespace trial = concordia::ana::surface::monad;
namespace nudge = concordia::control_cards::monad;
namespace asking = concordia::ana::monad;
using lapilli::sqlite::Database;
using lapilli::sqlite::Statement;

namespace {

Database open_file(const std::string& path) {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(path, options);
}

//updated_at は比べない。今の実装は、何も変わらなくても 1 分に 1 度、全部のカードに付け直す
std::string cards_of(const std::string& path) {
	std::string out;
	auto db = open_file(path);
	db.prepare("SELECT source_kind, source_key, card_kind, summary, human_action, project, link, state, raised_at, closed_at, close_reason, priority, remind_at, owner_user_id, created_at, "
		"(SELECT COUNT(*) FROM control_card_reminders r WHERE r.card_id = c.id) FROM control_cards c ORDER BY source_kind, source_key")
		.for_each([&](const Statement& row) {
			for (int i = 0; i < 16; ++i) out += row.column_is_null(i) ? "(なし)|" : row.column_text(i) + "|";
			out += "\n";
		});
	return out;
}

//今の実装と試作を、同じ台帳の上に並べる。カードの DB だけを分ける
struct Pair {
	SurfaceBench now;
	std::string card_path = now.dir.file("trial.db");
	std::unique_ptr<control_cards::ControlCardRepository> cards;
	std::vector<std::string> told_now, told_trial;	//開いた時の知らせ
	std::unique_ptr<trial::BoardEdges> edges;
	trial::Board<trial::BoardEdges> board;
	std::unique_ptr<nudge::ReminderEdges> nudge_edges;
	nudge::Ahead<nudge::ReminderEdges> nudges;
	std::vector<std::string> sent_now, sent_trial;
	int next_id = 0;

	Pair() {
		auto db = open_file(card_path);
		control_cards::ensure_schema(db);
		cards = std::make_unique<control_cards::ControlCardRepository>(std::move(db));
		now.cards->set_opened_listener([this](const auto& card) { told_now.push_back(card.source_kind + card.source_key + card.summary); });
		cards->set_opened_listener([this](const auto& card) { told_trial.push_back(card.source_kind + card.source_key + card.summary); });
		edges = std::make_unique<trial::BoardEdges>(open_file(now.dir.file("ana.db")), open_file(card_path),
			trial::BoardPorts{[this](const Pin& pin) { return now.runtime->action(pin); }, [this](const auto& person, const auto& role, const auto& project) { return now.runtime->config().has_role(person, role, project); },
				*cards, [this] { return "card-" + std::to_string(++next_id); }, [this] { return now.clock; }, "http://cc.test"});
		nudge_edges = std::make_unique<nudge::ReminderEdges>(open_file(card_path), [this](const nudge::Message& message) {
			sent_trial.push_back(std::string(message.source_key) + message.text);
			return std::optional<std::string>("c");
		}, [this] { return nudge::local_time(now.clock); }, [](const std::string&) {});
	}
	void tend() {
		now.runtime->sync_cards();
		board.tend_cards(*edges);
		const auto before = cards_of(now.dir.file("cc.db")), after = cards_of(card_path);
		if (before != after) throw std::runtime_error("カードが違う\n今の実装:\n" + before + "試作:\n" + after);
		LAPILLI_CHECK(told_now == told_trial);
	}
	void remind() {
		control_cards::run_reminders({*now.cards, [this](const control_cards::ReminderInput& input) {
			sent_now.push_back(input.card.source_key + input.text);
			return std::optional<std::string>("c");
		}, [this] { return now.clock; }, control_cards::is_quiet_hours_local, [](const std::string&) {}});
		nudges.tick(*nudge_edges);
		std::ranges::sort(sent_now);	//同じ時刻に上がったカードの順は、カードの ID (乱数) で決まる
		std::ranges::sort(sent_trial);
		LAPILLI_CHECK(sent_now == sent_trial);
	}
	void look(std::int64_t limit, const Person& person) {
		const auto runs = lapilli::json::stringify(surface::runs_view(*now.runtime, limit));
		const auto made = board.list_runs(*edges, limit);
		if (runs != made) throw std::runtime_error("実行の一覧が違う\n今の実装: " + runs + "\n試作: " + made);
		auto view = surface::decisions_view(*now.runtime, person);
		view["viewer"] = {{"verified", person.verified}};
		const auto asks = lapilli::json::stringify(view), written = board.list_questions(*edges, {person.id, person.verified});
		if (asks != written) throw std::runtime_error("判断の一覧が違う\n今の実装: " + asks + "\n試作: " + written);
	}
	//両方のカードに、ほかの人が同じ事をする
	void someone(const std::string& sql, const std::string& kind, const std::string& key) {
		for (const auto& path : {now.dir.file("cc.db"), card_path}) {
			auto db = open_file(path);
			db.prepare(sql).bind_all(kind, key).run();
		}
	}
	std::vector<Decision> open_decisions() {
		std::vector<Decision> out;
		now.runtime->read([&](LedgerTx& tx) { out = ledger::open_decisions(tx); });
		return out;
	}
	std::vector<Run> open_runs() {
		std::vector<Run> out;
		now.runtime->read([&](LedgerTx& tx) { out = ledger::open_runs(tx); });
		return out;
	}
};

const Person kOwner{"owner-1", true};

//タスクの版が変わる。開いている判断は、次に見直された時に新しい版で聞き直しになる
void rebase(Pair& p, int step) {
	for (const auto& run : p.open_runs()) {
		p.now.runtime->read([&](LedgerTx& tx) {
			auto work = ledger::work(tx, run.work).value();
			work.basis = TaskBasis{"t1", "p1", "task-" + run.id, "rev-" + std::to_string(step), "公開の前の確かめ", {}, {}, false};
			ledger::save(tx, work);
		});
	}
}

//乱数で 1 つ、何かをする
void act(Pair& p, std::mt19937& random, int step) {
	auto& engine = p.now.runtime->engine();
	const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
	const auto runs = p.open_runs();
	const auto asked = p.open_decisions();
	switch (pick(15)) {
	case 0: case 1: case 2: {
		const char* flows[] = {"release-check", "ship", "record-build"};
		auto request = p.now.request(flows[pick(3)], "s" + std::to_string(step));
		if (!request.entity.empty()) request.entity = "b" + std::to_string(step);
		request.title = "公開 \"" + std::to_string(step) + "\"";
		static_cast<void>(engine.start(request));
		return;
	}
	case 3: case 4: case 5: {
		if (asked.empty()) return;
		const auto& one = asked[pick(asked.size())];
		const DecisionChoice choices[] = {DecisionChoice::allow, DecisionChoice::deny, DecisionChoice::hold, DecisionChoice::request_cancel};
		engine.answer({one.id, one.rev, choices[pick(4)], kOwner, {}});
		return;
	}
	case 6: if (!runs.empty()) static_cast<void>(engine.cancel(runs[pick(runs.size())].id, kOwner, "requested")); return;
	case 7: if (!runs.empty()) static_cast<void>(engine.pause(runs[pick(runs.size())].id, kOwner)); return;
	case 8: if (!runs.empty()) static_cast<void>(engine.resume(runs[pick(runs.size())].id, kOwner)); return;
	case 9: if (!runs.empty()) static_cast<void>(engine.recheck(runs[pick(runs.size())].id, kOwner)); return;
	case 10: p.now.runtime->tick(); return;
	case 11: {
		const std::int64_t steps[] = {500, 30'000, 60'000, 61'000, 700'000, 86'400'000, 90'000'000};
		p.now.clock += steps[pick(7)];
		return;
	}
	case 12: {
		if (asked.empty()) return;
		const char* deeds[] = {"UPDATE control_cards SET state = 'discarded' WHERE source_kind = ? AND source_key = ? AND state = 'open'",
			"UPDATE control_cards SET state = 'closed', closed_at = 1, close_reason = 'x' WHERE source_kind = ? AND source_key = ? AND state = 'open'",
			"UPDATE control_cards SET human_action = '人が書いた', priority = 'high' WHERE source_kind = ? AND source_key = ?"};
		p.someone(deeds[pick(3)], surface::kDecisionCards, asked[pick(asked.size())].id);
		return;
	}
	case 13: if (pick(3) == 0) rebase(p, step); return;
	default:
		if (runs.empty()) return;
		p.someone("UPDATE control_cards SET state = 'closed', closed_at = 1, close_reason = 'x' WHERE source_kind = ? AND source_key = ? AND state = 'open'", surface::kAttentionCards, runs[pick(runs.size())].id);
	}
}

} // namespace

LAPILLI_TEST("判断カード、催促、実行の一覧、判断の一覧が、今の実装と 1 文字も違わない") {
	const Person people[] = {kOwner, {"reviewer-1", true}, {"operator-2", true}, {"owner-1", false}};
	int cards = 0, asks = 0;
	for (unsigned seed = 1; seed <= 12; ++seed) {
		Pair p;
		std::mt19937 random(seed);
		for (int step = 0; step < 120; ++step) {
			act(p, random, step);
			if (random() % 3 != 0) p.tend();	//見ない回が挟まっても、後で追いつく
			if (random() % 3 == 0) p.look(static_cast<std::int64_t>(random() % 2 ? 50 : 3), people[random() % 4]);
			if (random() % 4 == 0) {
				p.tend();
				p.remind();
			}
		}
		cards += static_cast<int>(p.told_trial.size());
		asks += static_cast<int>(p.sent_trial.size());
	}
	LAPILLI_CHECK(cards > 100);	//比べる物が無いまま通っていない事
	LAPILLI_CHECK(asks > 20);
}

LAPILLI_TEST("1 つ前の値を見る回りも、変化が止まれば同じ所に着く") {
	Pair p;
	std::mt19937 random(7);
	trial::Board<trial::BoardEdges> late;
	trial::BoardEdges other(open_file(p.now.dir.file("ana.db")), open_file(p.card_path), {[&](const Pin& pin) { return p.now.runtime->action(pin); }, [&](const auto& who, const auto& role, const auto& project) { return p.now.runtime->config().has_role(who, role, project); }, *p.cards, [&] { return "other-" + std::to_string(++p.next_id); },
		[&] { return p.now.clock; }, "http://cc.test"});
	const auto wanted = [](const auto& board) {
		std::vector<std::string> out;
		for (const auto& [item] : board.items.item.all) if (item) out.push_back(item->source_kind + item->source_key + item->summary + *item->human_action);
		std::ranges::sort(out);
		return out;
	};
	int behind = 0;
	constexpr int kSteps = 300;
	for (int step = 0; step < kSteps; ++step) {
		act(p, random, step);
		p.board.tend_cards(*p.edges);
		late.tend_cards_before(other);
		if (step % 3 == 0) static_cast<void>(late.list_runs_before(other, 50)), static_cast<void>(late.list_questions_before(other, {kOwner.id, true}));	//遅れた組でも落ちない
		behind += static_cast<int>(wanted(late) != wanted(p.board));
	}
	static_cast<void>(p.now.start("ship", "last"));	//比べる物が 1 つは残るように
	for (int round = 0; round < 4; ++round) late.tend_cards_before(other);
	p.board.tend_cards(*p.edges);
	LAPILLI_CHECK(!wanted(late).empty());
	for (int round = 0; round < 4; ++round) static_cast<void>(late.list_runs_before(other, 50)), static_cast<void>(late.list_questions_before(other, {kOwner.id, true}));
	LAPILLI_CHECK_EQ(late.list_runs_before(other, 50), p.board.list_runs(*p.edges, 50));
	LAPILLI_CHECK_EQ(late.list_questions_before(other, {kOwner.id, true}), p.board.list_questions(*p.edges, {kOwner.id, true}));
	LAPILLI_CHECK(wanted(late) == wanted(p.board));
	std::printf("# 1 つ前の値を見る回りで、出したいカードが、この回の値を見る回りと違った回: %d / %d\n", behind, kSteps);
}

LAPILLI_TEST("機能の宣言を後から引けるようになったら、台帳が変わらなくても書き直す") {
	Pair p;
	for (const char* flow : {"release-check", "ship", "record-build"}) static_cast<void>(p.now.start(flow, flow));
	for (int turn = 0; turn < 5; ++turn) p.now.runtime->tick();
	LAPILLI_CHECK(std::ranges::any_of(p.open_decisions(), [](const auto& one) { return one.pin.has_value(); }));
	bool known = false;
	trial::Board<trial::BoardEdges> board;
	trial::BoardEdges edges(open_file(p.now.dir.file("ana.db")), open_file(p.card_path), {[&](const Pin& pin) { return known ? p.now.runtime->action(pin) : nullptr; }, [](const auto&, const auto&, const auto&) { return true; }, *p.cards, [] { return std::string("x"); },
		[&] { return p.now.clock; }, "http://cc.test"});
	const auto read = [&](auto& from, auto& through) { return from.list_questions(through, {kOwner.id, false}); };
	LAPILLI_CHECK(read(board, edges) != read(p.board, *p.edges));
	known = true;
	LAPILLI_CHECK_EQ(read(board, edges), read(p.board, *p.edges));
}

LAPILLI_TEST("行の入れ物: 見ている列の変わった行だけを作り直し、時刻で変わる値は時刻でも作り直す") {
	namespace harmony = concordia::harmony;
	harmony::Column<int> seen, twice;
	const auto put = [&](std::vector<harmony::Row> rows, std::vector<int> next) { seen.take({std::move(rows), std::move(next), {}}); };
	std::vector<harmony::Row> made;
	const auto turn = [&] {
		made.clear();
		twice.take(harmony::remake(twice, 0, [&](harmony::Row row) { return made.push_back(row), seen[row] * 2; }, seen));
		return made;
	};
	using Rows = std::vector<harmony::Row>;
	put({0, 1, 2}, {5, 0, 7});	//行 1 は、初めの値のまま増える
	LAPILLI_CHECK(turn() == (Rows{0, 1, 2}));
	LAPILLI_CHECK(twice.all == (std::vector{10, 0, 14}));
	LAPILLI_CHECK(turn().empty());
	put({2}, {7});	//同じ値を入れても、変わった事にならない
	LAPILLI_CHECK(turn().empty());
	put({3}, {0});
	LAPILLI_CHECK(turn() == (Rows{3}));
	put({1}, {4});
	LAPILLI_CHECK(turn() == (Rows{1}));

	struct Until {
		std::int64_t from = 0, until = 0;
	};
	harmony::Column<Until> dated;
	const auto at = [&](std::int64_t now) {
		made.clear();
		dated.take(harmony::remake(dated, now, [&](harmony::Row row) { return made.push_back(row), Until{now, now + 10 * (row + 1)}; }, seen));
		return made;
	};
	LAPILLI_CHECK(at(100) == (Rows{0, 1, 2, 3}));
	LAPILLI_CHECK(at(109).empty());
	LAPILLI_CHECK(at(110) == (Rows{0}));
	LAPILLI_CHECK(at(99) == (Rows{0, 1, 2, 3}));	//時計が戻った
}

namespace {

//書く先を DB の代わりに手元へ置く端。台帳は今のエンジンが書く
struct AnswerNotes {
	Pair& p;
	const AnswerRequest& request;
	std::string role{};
	asking::Question question{};
	asking::Weighed said{};
	std::optional<Approval> approval{};
	std::optional<asking::Move> move{};

	struct Group {
		void commit() {}
	};
	Group together() { return {}; }
	asking::Reply reply() { return {request.rev, request.choice, request.person}; }
	asking::Time clock() { return {p.now.clock}; }
	asking::Rights rights() {
		asking::Rights out;
		p.now.runtime->read([&](LedgerTx& tx) {
			const auto known = ledger::versions(tx, request.decision);
			if (known.empty()) return;
			const auto asked = std::ranges::find(known, request.rev, &Decision::rev);
			const auto& decision = asked == known.end() ? known.back() : *asked;
			const auto& config = p.now.runtime->config();
			out.may_decide = config.has_role(request.person.id, decision.role, decision.project);
			out.may_operate = request.person.verified && (ledger::run(tx, decision.run)->requester == request.person.id || config.has_role(request.person.id, kOperatorRole, decision.project));
		});
		return out;
	}
	asking::Question read() {
		asking::Question out;
		p.now.runtime->read([&](LedgerTx& tx) {
			out = {};
			out.versions = ledger::versions(tx, request.decision);
			if (out.versions.empty()) return;
			out.run = ledger::run(tx, out.versions.front().run).value();
			const auto flow = parse_flow(*ledger::flow_json(tx, out.run.flow_digest)).value();
			out.state = *flow.state(out.run.state);
			const auto action = out.run.step.pin ? p.now.runtime->action(*out.run.step.pin) : nullptr;
			const auto work = ledger::work(tx, out.run.work);
			out.task_revision = work->basis ? work->basis->revision : "";
			out.policy_rev = Policy{}.rev;
			out.role = approval_need(out.state, action.get()).role;
			out.approval_id = "apr";
		});
		question = out;
		return out;
	}
	void keep_decision(const asking::Weighed&) {}
	void keep_approval(const Approval& one) { approval = one; }
	void keep_run(const asking::Move& one) { move = one; }
	void tell(const asking::Weighed& one) { said = one; }
};

std::int64_t last_seq(Pair& p) {
	std::int64_t at = 0;
	p.now.runtime->read([&](LedgerTx& tx) {
		for (auto page = tx.history({}, at, 1000); !page.empty(); page = tx.history({}, at, 1000)) at = page.back().seq;
	});
	return at;
}

} // namespace

LAPILLI_TEST("人の答え: 判断、許可、実行がそれぞれ自分を決めても、今のエンジンと同じ所に進む") {
	std::map<AnswerOutcome, int> seen;
	for (unsigned seed = 1; seed <= 8; ++seed) {
		Pair p;
		std::mt19937 random(seed);
		std::vector<std::string> known;
		for (int step = 0; step < 150; ++step) {
			act(p, random, step);
			for (const auto& one : p.open_decisions()) if (!std::ranges::contains(known, one.id)) known.push_back(one.id);
			if (random() % 8 == 0) rebase(p, step);
			if (known.empty()) continue;
			const DecisionChoice choices[] = {DecisionChoice::allow, DecisionChoice::allow, DecisionChoice::deny, DecisionChoice::hold, DecisionChoice::request_cancel};
			const Person people[] = {kOwner, kOwner, kOwner, {"reviewer-1", true}, {"operator-2", true}, {"owner-1", false}};
			const AnswerRequest request{random() % 20 == 0 ? "ない" : known[random() % known.size()], static_cast<std::int64_t>(1 + random() % 3 / 2), choices[random() % 5], people[random() % 6], {}};
			AnswerNotes notes{p, request};
			asking::run(notes);
			const auto before = last_seq(p);
			const auto reply = p.now.runtime->engine().answer(request);
			++seen[reply.outcome];
			LAPILLI_CHECK_EQ(name_of(notes.said.outcome), name_of(reply.outcome));
			LAPILLI_CHECK_EQ(notes.said.message, reply.message);
			if (reply.outcome == AnswerOutcome::not_found) continue;

			p.now.runtime->read([&](LedgerTx& tx) {
				const auto after = ledger::versions(tx, request.decision);
				const auto run = ledger::run(tx, notes.question.run.id).value();
				LAPILLI_CHECK_EQ(after.size(), notes.question.versions.size() + (notes.said.again ? 1 : 0));
				for (const auto& was : notes.question.versions) {
					auto want = notes.said.next && notes.said.next->rev == was.rev ? *notes.said.next : was;
					if (notes.said.outcome == AnswerOutcome::cancelling) want = asking::retire(want, run).value_or(want);	//取り消せた実行を見て、判断が自分で閉じる
					auto got = *std::ranges::find(after, was.rev, &Decision::rev);
					if (notes.approval && want.rev == notes.said.next->rev) {
						auto approval = ledger::approval(tx, got.approval).value();
						LAPILLI_CHECK_EQ(approval.kick, got.kick);
						want.approval = got.approval, want.kick = got.kick;	//ID は乱数。依頼は、この先でエンジンが作る
						auto made = *notes.approval;
						made.id = approval.id, made.kick = approval.kick;
						LAPILLI_CHECK_EQ(to_json(made).dump(), to_json(approval).dump());
					}
					LAPILLI_CHECK_EQ(to_json(want).dump(), to_json(got).dump());
				}
				if (notes.said.again) LAPILLI_CHECK_EQ(to_json(*notes.said.again).dump(), to_json(after.back()).dump());

				std::string entered;
				bool asked = false;
				for (const auto& entry : tx.history(notes.question.run.id, before, 1000)) {
					if (entry.kind == "step.entered" && entered.empty()) entered = entry.body.at("state").get<std::string>();
					asked = asked || (entry.kind == "kick.prepared" && entered.empty());
				}
				const bool moves = notes.move && reply.outcome != AnswerOutcome::cancelling;
				if (reply.outcome == AnswerOutcome::cancelling) return;
				LAPILLI_CHECK_EQ(entered, moves ? notes.move->to : std::string());
				LAPILLI_CHECK_EQ(asked, moves && notes.move->asks_service);
			});
		}
	}
	for (const auto outcome : {AnswerOutcome::allowed, AnswerOutcome::denied, AnswerOutcome::held, AnswerOutcome::expired, AnswerOutcome::replayed, AnswerOutcome::cancelling, AnswerOutcome::not_found, AnswerOutcome::unverified,
			AnswerOutcome::forbidden, AnswerOutcome::conflict, AnswerOutcome::superseded, AnswerOutcome::stale}) {
		if (seen[outcome] == 0) throw std::runtime_error("比べていない答え: " + std::string(name_of(outcome)));
	}
}
