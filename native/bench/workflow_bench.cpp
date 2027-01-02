// Domain: ana-engine
// ワークフローの画面と判断カードの試作の速さを、今の実装と同じ条件で測る。結果は spec/plan/2027-01-02-monad-workflow-trial.md。
//   concordia_bench_workflow <開いている実行の数> [カード|一覧|記憶]
// 台帳は本物のエンジンで作る。同じ台帳を見て、カードの DB だけを形ごとに分ける。
#include "ana/ledger/ledger.hpp"
#include "ana/surface/board_edges.hpp"
#include "ana/surface/cards.hpp"
#include "ana/surface/views.hpp"
#include "ana/surface_bench.hpp"
#include "meter.hpp"
#include "workflow-board.harmony.hpp"

#include <malloc.h>
#include <unordered_map>

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;
using namespace concordia::bench;
namespace trial = concordia::ana::surface::monad;
using lapilli::sqlite::Database;
using lapilli::sqlite::Statement;

namespace {

Database open_file(const std::string& path) {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	options.wal = true;
	return Database::open(path, options);
}

//今の card_items のまま、1 件ずつの引きだけを、まとめて読んだ物に替える台帳
class BatchedTx final : public LedgerTx {
public:
	using Cache = std::unordered_map<std::string, std::pair<std::string, Json>>;	//前に読み解いた物。文字が同じなら使い回す
	BatchedTx(Database& db, Cache* cache) : db_(db), cache_(cache) {
		db_.prepare("SELECT w.kind, w.id, w.body FROM ana_lookup l JOIN ana_lookup x ON x.kind = 'run' AND x.id = l.id AND x.scope = 'work' JOIN ana_records w ON w.kind = 'work' AND w.id = x.value "
			"WHERE l.kind = 'run' AND l.scope = 'open' AND l.value = '1' UNION ALL SELECT d.kind, d.id, d.body FROM ana_lookup l JOIN ana_records d ON d.kind = 'decision' AND d.id = l.id WHERE l.kind = 'decision' AND l.scope = 'open' AND l.value = '1'")
			.for_each([&](const Statement& row) { read_.emplace(row.column_text(0) + row.column_text(1), parse(row.column_text(0) + row.column_text(1), row.column_text(2))); });
	}
	std::optional<Json> load(std::string_view kind, std::string_view id) override {
		if (kind != "flow") {
			const auto at = read_.find(std::string(kind) + std::string(id));
			return at == read_.end() ? std::nullopt : std::optional(at->second);
		}
		return db_.prepare("SELECT body FROM ana_records WHERE kind = ? AND id = ?").bind_all(kind, id).first([](const Statement& row) { return lapilli::json::parse(row.column_text(0)); });
	}
	std::vector<Json> find(std::string_view kind, std::string_view scope, std::string_view value) override {
		std::vector<Json> out;
		db_.prepare("SELECT r.body, r.id FROM ana_lookup l JOIN ana_records r ON r.kind = l.kind AND r.id = l.id WHERE l.kind = ? AND l.scope = ? AND l.value = ? ORDER BY r.row_id")
			.bind_all(kind, scope, value)
			.for_each([&](const Statement& row) { out.push_back(parse(std::string(kind) + row.column_text(1), row.column_text(0))); });
		return out;
	}
	void save(std::string_view, std::string_view, const Json&, const RecordKeys&) override { throw std::logic_error("読むだけ"); }
	std::vector<Json> recent(std::string_view, std::int64_t) override { throw std::logic_error("使わない"); }
	std::optional<std::string> owner(std::string_view, std::string_view) override { throw std::logic_error("使わない"); }
	void append(const HistoryEntry&) override { throw std::logic_error("読むだけ"); }
	std::vector<HistoryEntry> history(std::string_view, std::int64_t, std::int64_t) override { throw std::logic_error("使わない"); }
	std::vector<std::pair<std::string, std::int64_t>> history_counts(std::int64_t) override { throw std::logic_error("使わない"); }
	Lease lease() override { throw std::logic_error("使わない"); }
	void set_lease(const Lease&) override { throw std::logic_error("読むだけ"); }

private:
	Json parse(const std::string& key, std::string text) {
		if (cache_ == nullptr) return lapilli::json::parse(text);
		auto& [known, value] = (*cache_)[key];
		if (known != text) {
			value = lapilli::json::parse(text);
			known = std::move(text);
		}
		return value;
	}
	Database& db_;
	Cache* cache_;
	std::unordered_map<std::string, Json> read_;
};

//Runtime::sync_cards と sync_source_cards の作りのまま、読みをまとめた物。only_changed なら中身の変わったカードだけを書き、keeps なら同じ文字の記録を読み解かない
struct Batched {
	SurfaceBench& now;
	Database ledger, cards;
	control_cards::ControlCardRepository repo;
	bool only_changed, keeps;
	BatchedTx::Cache cache{};
	std::vector<control_cards::CardSourceItem> shown{};
	std::int64_t shown_at = 0;

	Batched(SurfaceBench& bench, const std::string& path, bool only, bool keep)
		: now(bench), ledger(open_file(bench.dir.file("ana.db"))), cards(open_file(path)), repo(fresh(path)), only_changed(only), keeps(keep) {}
	static Database fresh(const std::string& path) {
		auto db = open_file(path);
		control_cards::ensure_schema(db);
		return db;
	}
	static bool same(const control_cards::CardSourceItem& a, const control_cards::CardSourceItem& b) {
		return a.source_kind == b.source_kind && a.source_key == b.source_key && a.summary == b.summary && a.human_action == b.human_action;
	}
	std::size_t sync() {
		std::vector<control_cards::CardSourceItem> items;
		{
			lapilli::sqlite::Transaction same_time(ledger);
			BatchedTx tx(ledger, keeps ? &cache : nullptr);
			items = surface::card_items(tx, {[this](const Pin& pin) { return now.runtime->action(pin); }, "http://cc.test", now.clock});
			same_time.commit();
		}
		if (std::ranges::equal(items, shown, same) && now.clock - shown_at < 60000) return 0;
		std::unordered_map<std::string, trial::Kept> kept;
		cards.prepare("SELECT id, source_kind, source_key, summary, state = 'open', link, human_action FROM control_cards WHERE source_kind IN (?, ?) AND state <> 'closed'")
			.bind_all(surface::kDecisionCards, surface::kAttentionCards)
			.for_each([&](const Statement& row) {
				trial::Kept one{row.column_text(0), row.column_text(1), row.column_text(2), row.column_text(3), row.column_int64(4) != 0, row.column_optional<std::string>(5), row.column_optional<std::string>(6), {}, {}};
				kept.emplace(one.source_kind + "|" + one.source_key, std::move(one));
			});
		for (const auto& item : items) {
			const auto at = kept.find(item.source_kind + "|" + item.source_key);
			if (at == kept.end()) repo.open(shared::random_uuid(), item, now.clock);
			else if (at->second.open && !(only_changed && at->second.summary == item.summary && at->second.link == item.link && at->second.human_action == item.human_action)) repo.refresh(at->second.id, item, now.clock);
			if (at != kept.end()) kept.erase(at);
		}
		for (const auto& [key, card] : kept) if (card.open) repo.close(card.id, "source_resolved", now.clock);
		shown = std::move(items);
		shown_at = now.clock;
		return shown.size();
	}
};

struct Monad {
	control_cards::ControlCardRepository repo;
	trial::BoardEdges edges;
	trial::Board<trial::BoardEdges> board;
	Monad(SurfaceBench& now, const std::string& path)
		: repo(Batched::fresh(path)), edges(open_file(now.dir.file("ana.db")), open_file(path),
			trial::BoardPorts{[&now](const Pin& pin) { return now.runtime->action(pin); }, [&now](const auto& person, const auto& role, const auto& project) { return now.runtime->config().has_role(person, role, project); },
				repo, shared::random_uuid, [&now] { return now.clock; }, "http://cc.test"}) {}
};

//人の答え待ち、止まっている物、進んでいる物を 3 分の 1 ずつ。終わった実行を 60 件
struct Ledger {
	SurfaceBench now;
	std::vector<std::string> waiting, moving;
	int turn = 0;

	explicit Ledger(int count) {
		open_file(now.dir.file("cc.db"));	//今の実装のカードの DB も、ほかの形と同じ WAL にする
		auto& engine = now.runtime->engine();
		const Person owner{"owner-1", true};
		const auto start = [&](const std::string& flow, int i) {
			auto request = now.request(flow, "s" + std::to_string(i));
			if (!request.entity.empty()) request.entity = "b" + std::to_string(i);
			request.title = "公開の前の確かめ " + std::to_string(i);
			auto made = engine.start(request);
			if (!made) throw std::runtime_error(made.error().message);
			return made->run;
		};
		for (int i = 0; i < 60; ++i) static_cast<void>(engine.cancel(start("release-check", 1000000 + i).id, owner, "requested"));
		for (int i = 0; i < count; ++i) {
			auto run = start(i % 3 == 0 ? "record-build" : i % 3 == 1 ? "ship" : "release-check", i);
			if (i % 3 == 0) {
				waiting.push_back(run.id);
				continue;
			}
			now.runtime->read([&](LedgerTx& tx) {
				run.status = i % 3 == 1 ? RunStatus::blocked : RunStatus::running;
				run.reason = i % 3 == 1 ? "incomplete" : "";
				ledger::save(tx, run);
			});
			if (i % 3 == 2) moving.push_back(run.id);
		}
	}
	//進んでいる実行の記録が 1 件変わる。人に見える所は変わらない
	//書くのはエンジンと同じ接続。今の実装は、読む時もこの接続を使う
	void step() {
		now.runtime->read([&](LedgerTx& tx) {
			auto run = ledger::run(tx, moving[static_cast<std::size_t>(++turn) % moving.size()]).value();
			++run.step.probes;
			ledger::save(tx, run);
		});
	}
	//答えを待つ判断の文が、count 件変わる
	void reword(std::size_t count) {
		++turn;
		now.runtime->read([&](LedgerTx& tx) {
			for (std::size_t i = 0; i < std::min(count, waiting.size()); ++i) {
				const auto run = ledger::run(tx, waiting[i]).value();
				auto decision = ledger::decision(tx, run.step.decision).value();
				decision.command = "登録する (" + std::to_string(turn) + ")";
				ledger::save(tx, decision);
			}
		});
	}
};

void cards(Ledger& ledger, const std::string& label, int rounds) {
	auto& now = ledger.now;
	Batched batched(now, now.dir.file("b.db"), false, false), fewer(now, now.dir.file("c.db"), true, false), kept(now, now.dir.file("g.db"), true, true);
	Monad monad(now, now.dir.file("d.db")), late(now, now.dir.file("e.db"));
	const auto forms = [&] {
		return std::vector<Form>{{"今の実装", [&] { now.runtime->sync_cards(); return std::size_t{1}; }}, {"今の作り + まとめ読み", [&] { return batched.sync(); }},
			{"上 + 変わった物だけ書く", [&] { return fewer.sync(); }},
			{"上 + 同じ文字は読み解かない", [&] { return kept.sync(); }}, {"MONAD (この回の値)", [&] { monad.board.tend_cards(monad.edges); return std::size_t{1}; }},
			{"MONAD (1 つ前の値)、1 回り", [&] { late.board.tend_cards_before(late.edges); return std::size_t{1}; }}};
	};
	const auto run = [&](const std::string& title, int times, const std::function<void(std::size_t)>& before) {
		auto all = forms();
		measure(label + "、" + title, all, times, before);
	};
	run("最初の 1 分 (慣らし)", 3, [&](std::size_t) { now.clock += 60000; });
	run("何も書かれていない", rounds, [](std::size_t) {});
	run("進んでいる 1 件が書かれた。カードは変わらない", rounds, [&](std::size_t) { ledger.step(); });
	run("判断 1 件の文が変わった", rounds, [&](std::size_t) { ledger.reword(1); });
	run("判断の全部の文が変わった", std::max(rounds / 4, 5), [&](std::size_t) { ledger.reword(ledger.waiting.size()); });
	run("1 分たった。何も変わらない", rounds, [&](std::size_t) { now.clock += 60000; });
	//1 つ前の値を見る形で、判断の変化がカードに届くまで
	std::vector<Form> reach{{"MONAD (この回の値)、カードに届くまで", [&] { monad.board.tend_cards(monad.edges); return std::size_t{1}; }},
		{"MONAD (1 つ前の値)、カードに届くまで", [&] {
			const auto mark = late.board.items.settled.all.mark;
			std::size_t n = 0;
			do late.board.tend_cards_before(late.edges), ++n; while (late.board.items.settled.all.mark == mark);
			static std::size_t told = 0;
			if (told != n) std::printf("(カードに届くまで %zu 回り)\n", told = n);
			return n;
		}}};
	measure(label + "、判断 1 件の文が変わった", reach, rounds, [&](std::size_t) { ledger.reword(1); });
}

void lists(Ledger& ledger, const std::string& label, int rounds) {
	auto& now = ledger.now;
	const Person owner{"owner-1", true};
	Monad monad(now, now.dir.file("d.db")), fresh(now, now.dir.file("f.db"));
	const auto runs = [&] {
		return std::vector<Form>{{"今の実装", [&] { return lapilli::json::stringify(surface::runs_view(*now.runtime, 50)).size(); }},
			{"まとめ読みだけ (覚えずに毎回作る)", [&] {
				trial::BoardEdges edges(open_file(now.dir.file("ana.db")), open_file(now.dir.file("f.db")), {[&](const Pin& pin) { return now.runtime->action(pin); }, {}, fresh.repo, shared::random_uuid, [&] { return now.clock; }, ""});
				return trial::Board<trial::BoardEdges>{}.list_runs(edges, 50).size();
			}}, {"MONAD (この回の値)", [&] { return monad.board.list_runs(monad.edges, 50).size(); }}};
	};
	const auto asks = [&] {
		return std::vector<Form>{{"今の実装", [&] {
			auto view = surface::decisions_view(*now.runtime, owner);
			view["viewer"] = {{"verified", true}};
			return lapilli::json::stringify(view).size();
		}}, {"まとめ読みだけ (覚えずに毎回作る)", [&] {
			trial::BoardEdges edges(open_file(now.dir.file("ana.db")), open_file(now.dir.file("f.db")), {[&](const Pin& pin) { return now.runtime->action(pin); },
				[&](const auto& person, const auto& role, const auto& project) { return now.runtime->config().has_role(person, role, project); }, fresh.repo, shared::random_uuid, [&] { return now.clock; }, ""});
			return trial::Board<trial::BoardEdges>{}.list_questions(edges, {owner.id, true}).size();
		}}, {"MONAD (この回の値)", [&] { return monad.board.list_questions(monad.edges, {owner.id, true}).size(); }}};
	};
	for (const auto& [name, form] : {std::pair<std::string, std::function<std::vector<Form>()>>{"実行の一覧", runs}, {"判断の一覧", asks}}) {
		auto still = form();
		measure(label + "、" + name + "、何も書かれていない", still, rounds, [](std::size_t) {});
		auto one = form();
		measure(label + "、" + name + "、1 件が変わった", one, rounds, [&](std::size_t) { ledger.reword(1); });
		auto all = form();
		measure(label + "、" + name + "、答え待ちの全部が変わった", all, std::max(rounds / 4, 5), [&](std::size_t) { ledger.reword(ledger.waiting.size()); });
	}
}

//盤と端が覚えておく分。両方の一覧とカードを 1 回ずつ見た後
void memory(Ledger& ledger, const std::string& label) {
	const auto before = ::mallinfo2().uordblks;
	Monad monad(ledger.now, ledger.now.dir.file("m.db"));
	monad.board.tend_cards(monad.edges);
	sink = sink + monad.board.list_runs(monad.edges, 50).size() + monad.board.list_questions(monad.edges, {"owner-1", true}).size();
	std::printf("| %s | 覚えておく分 (DB の接続 3 本を含む) | %.0f KB | | | |\n", label.c_str(), static_cast<double>(::mallinfo2().uordblks - before) / 1024);
}

} // namespace

int main(int count, char** words) {
	const int size = count > 1 ? std::atoi(words[1]) : 100;
	const std::string only = count > 2 ? words[2] : "";
	Ledger ledger(size);
	const auto label = std::to_string(size) + " 件";
	const int rounds = size >= 1000 ? 20 : size >= 100 ? 100 : 200;
	std::printf("| 場面 | 形 | 中央値 μs | 99%% 点 μs | 場所の確保 | DB の文 |\n|---|---|---|---|---|---|\n");
	memory(ledger, label);
	if (only == "記憶") return 0;
	if (only != "一覧") cards(ledger, label, rounds);
	if (only != "カード") lists(ledger, label, rounds);
}
