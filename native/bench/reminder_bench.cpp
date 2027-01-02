// Domain: control-cards
// 催促の試作と投機の例の速さを、今の実装と同じ条件で測る。結果は spec/plan/2027-01-02-monad-reminder-trial.md。
//   concordia_bench_reminder <DB を置くフォルダ> [催促|判断|投機]
// 同じ DB、同じ時計、何もせず届いた事にする送り手。並べ方の順で得をしないように、形を 1 回ずつ順に回す。
#include "card-reminder.harmony.hpp"
#include "control_cards/answer_edges.hpp"
#include "control_cards/reminder.hpp"
#include "control_cards/reminder_edges.hpp"
#include "control_cards/schema.hpp"

#include <lapilli/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <functional>
#include <new>
#include <thread>
#include <unordered_map>

struct sqlite3;
struct sqlite3_stmt;

namespace {
std::atomic<std::uint64_t> allocations{0}, queries{0};
}
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"	//数えるための new と delete は、malloc と free で対になっている
void* operator new(std::size_t size) {
	allocations.fetch_add(1, std::memory_order_relaxed);
	if (void* made = std::malloc(size ? size : 1)) return made;
	throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

extern "C" {
int __real_sqlite3_prepare_v2(sqlite3*, const char*, int, sqlite3_stmt**, const char**);
int __wrap_sqlite3_prepare_v2(sqlite3* db, const char* sql, int size, sqlite3_stmt** out, const char** tail) {
	queries.fetch_add(1, std::memory_order_relaxed);
	return __real_sqlite3_prepare_v2(db, sql, size, out, tail);
}
}

using namespace concordia;
using namespace concordia::control_cards;
namespace trial = concordia::control_cards::monad;
using lapilli::sqlite::Database;
using Clock = std::chrono::steady_clock;

namespace {

constexpr std::int64_t kNow = 1765700000000, kHour = 3'600'000;
volatile std::size_t sink = 0;

double micros(Clock::time_point from) { return std::chrono::duration<double, std::micro>(Clock::now() - from).count(); }

Database open_file(const std::string& path) {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	options.wal = true;
	return Database::open(path, options);
}

struct Form {
	std::string name;
	std::function<std::size_t()> body;
	std::vector<double> times{};
	std::uint64_t allocated = 0, queried = 0;
};

//形を順に回し、時間、確保、DB を引いた回数を見る。before は測らない
void measure(const std::string& title, std::vector<Form>& forms, int rounds, const std::function<void(std::size_t)>& before) {
	for (int round = 0; round < rounds + 2; ++round) {
		for (std::size_t i = 0; i < forms.size(); ++i) {
			auto& form = forms[(i + static_cast<std::size_t>(round)) % forms.size()];
			before(static_cast<std::size_t>(round));
			const auto allocated = allocations.load(), queried = queries.load();
			const auto from = Clock::now();
			sink = sink + form.body();
			const auto took = micros(from);
			form.allocated = allocations.load() - allocated;
			form.queried = queries.load() - queried;
			if (round >= 2) form.times.push_back(took);
		}
	}
	for (auto& form : forms) {
		std::ranges::sort(form.times);
		std::printf("| %s | %s | %.1f | %.1f | %llu | %llu |\n", title.c_str(), form.name.c_str(), form.times[form.times.size() / 2], form.times[(form.times.size() * 99) / 100],
			static_cast<unsigned long long>(form.allocated), static_cast<unsigned long long>(form.queried));
	}
	std::fflush(stdout);
}

ControlCard card_at(int i) {
	ControlCard card;
	card.id = "card-" + std::to_string(1000000 + i);
	card.source_kind = i % 10 == 0 ? "owner-task" : i % 3 == 0 ? "human-command" : "hub:actio";
	card.source_key = "key-" + std::to_string(i);
	card.summary = "レビューの結果を見て、次に進めてよいかを決めてほしい (" + std::to_string(i) + ")。期限は今週の終わりで、変えた所は 3 つある。";
	if (i % 2) card.project = "LUD";
	if (i % 4 == 0) card.link = "https://example.test/cards/" + std::to_string(i);
	if (i % 3 == 0) card.assignee = "123456789012345678";
	card.raised_at = kNow - kHour * (1 + i % 50);
	return card;
}

void fill(Database& db, int count) {
	ensure_schema(db);
	lapilli::sqlite::Transaction group(db);
	auto cards = db.prepare("INSERT INTO control_cards (id, source_kind, source_key, card_kind, summary, project, link, state, raised_at, assignee, remind_at, created_at, updated_at) VALUES (?, ?, ?, 'human_judgment', ?, ?, ?, 'open', ?, ?, ?, ?, ?)");
	auto reminders = db.prepare("INSERT INTO control_card_reminders (card_id, sent_at, channel, text) VALUES (?, ?, 'c', '前の催促')");
	for (int i = 0; i < count; ++i) {
		const auto card = card_at(i);
		cards.bind_all(card.id, card.source_kind, card.source_key, card.summary, card.project, card.link, card.raised_at, card.assignee, kNow + 24 * kHour, kNow, kNow);
		cards.run();
		for (int past = 1; past <= 3; ++past) {
			reminders.bind_all(card.id, kNow - past * 24 * kHour);
			reminders.run();
		}
	}
	group.commit();
}

//due 枚だけを、今が催促の時刻の物に戻す。送った記録は消す
void rewind(Database& db, int due) {
	lapilli::sqlite::Transaction group(db);
	auto late = db.prepare("UPDATE control_cards SET remind_at = ?");
	late.bind_all(kNow + 24 * kHour);
	late.run();
	auto now = db.prepare("UPDATE control_cards SET remind_at = ? WHERE id IN (SELECT id FROM control_cards WHERE source_kind <> 'owner-task' ORDER BY id LIMIT ?)");
	now.bind_all(kNow - 1000, due);
	now.run();
	auto sent = db.prepare("DELETE FROM control_card_reminders WHERE sent_at >= ?");
	sent.bind_all(kNow);
	sent.run();
	group.commit();
}

//今の作りのまま、最後の催促だけをまとめて 1 回で読む物。どの得がまとめ読みの分かを見るため
std::size_t batched(ControlCardRepository& repo, Database& db) {
	std::unordered_map<std::string, std::int64_t> last;
	auto all = db.prepare("SELECT r.card_id, MAX(r.sent_at) FROM control_card_reminders r JOIN control_cards c ON c.id = r.card_id WHERE c.state = 'open' GROUP BY r.card_id");
	all.for_each([&](const auto& row) { last.emplace(row.column_text(0), row.column_int64(1)); });
	std::size_t sent = 0;
	for (const auto& card : repo.list_open()) {
		const auto at = last.find(card.id);
		if (decide_reminder(card, at == last.end() ? std::nullopt : std::optional(at->second), kNow, is_quiet_hours_local(kNow)) != ReminderDecision::send) continue;
		const auto text = render_reminder(card, kNow, card.raised_at);
		repo.record_reminder(card.id, kNow, "channel", text);
		repo.reschedule(card.id, next_remind_at(kNow), kNow);
		++sent;
	}
	return sent;
}

void reminders_with_db(const std::string& folder, int count) {
	const auto path = folder + "/reminder-" + std::to_string(count) + ".db";
	auto db = open_file(path);
	fill(db, count);
	ControlCardRepository repo(open_file(path));
	auto reader = open_file(path);
	trial::ReminderEdges edges(open_file(path), [](const trial::Message&) { return std::optional<std::string>("channel"); }, [] { return trial::local_time(kNow); }, [](const std::string&) {});
	trial::Ahead<trial::ReminderEdges> ahead;
	const ReminderPorts ports{repo, [](const ReminderInput&) { return std::optional<std::string>("channel"); }, [] { return kNow; }, is_quiet_hours_local, [](const std::string&) {}};
	const auto forms = [&] {
		return std::vector<Form>{{"今の実装", [&] { return run_reminders(ports).size(); }}, {"今の作り + まとめ読み", [&] { return batched(repo, reader); }},
			{"MONAD (毎回見る)", [&] { return trial::run(edges).size(); }}, {"MONAD (次の時刻まで寝る)", [&] { return ahead.tick(edges).size(); }}};
	};
	const auto label = std::to_string(count) + " 枚";
	const int rounds = count >= 10000 ? 100 : count >= 1000 ? 300 : 1000;
	rewind(db, 0);
	{
		auto all = forms();
		measure(label + "、送る物 0、変化 0", all, rounds, [](std::size_t) {});
	}
	const int few = std::max(1, count / 100);
	for (const int changed : {few, count}) {
		auto all = forms();
		auto touch = db.prepare("UPDATE control_cards SET updated_at = updated_at + 1 WHERE rowid <= ?");
		measure(label + "、送る物 0、変化 " + std::to_string(changed), all, std::min(rounds, count >= 10000 ? 40 : 300), [&](std::size_t) {
			touch.bind_all(changed);
			touch.run();
		});
	}
	for (const int due : {few, count}) {
		if (due > 1000) continue;	//1 枚ずつ確定するので、測る間が長くなる
		auto all = forms();
		measure(label + "、送る物 " + std::to_string(due), all, due >= 1000 ? 12 : due >= 100 ? 60 : 200, [&](std::size_t) { rewind(db, due); });
	}
}

//DB に触らず、1 回の見直しの判断だけ。送る物は無い
void decisions(int count) {
	std::vector<ControlCard> cards;
	std::vector<std::optional<std::int64_t>> last;
	trial::Snapshot seen;
	for (int i = 0; i < count; ++i) {
		auto card = card_at(i);
		card.remind_at = kNow + 24 * kHour;
		seen.cards.remind_at.push_back(trial::wished_at(card.source_kind, card.remind_at));
		seen.reminders.last_sent_at.push_back(kNow - 24 * kHour);
		cards.push_back(std::move(card));
		last.push_back(kNow - 24 * kHour);
	}
	constexpr int kTimes = 50;	//1 回が短すぎるので、まとめて測って割る
	std::vector<Form> all{{"今の判断", [&] {
		std::size_t send = 0;
		for (int t = 0; t < kTimes; ++t) for (std::size_t i = 0; i < cards.size(); ++i) send += decide_reminder(cards[i], last[i], kNow, is_quiet_hours_local(kNow)) == ReminderDecision::send;
		return send;
	}}, {"今の判断 (深夜帯は 1 回だけ見る)", [&] {
		std::size_t send = 0;
		for (int t = 0; t < kTimes; ++t) {
			const bool quiet = is_quiet_hours_local(kNow);
			for (std::size_t i = 0; i < cards.size(); ++i) send += decide_reminder(cards[i], last[i], kNow, quiet) == ReminderDecision::send;
		}
		return send;
	}}, {"MONAD の判断 (列でまとめて)", [&] {
		std::size_t send = 0;
		for (int t = 0; t < kTimes; ++t) send += trial::find_due(seen.cards, seen.reminders, trial::Place{}, trial::local_time(kNow + t)).has_value();
		return send;
	}}, {"次に動く時刻の計算", [&] {
		std::size_t at = 0;
		for (int t = 0; t < kTimes; ++t) at += static_cast<std::size_t>(trial::next_wake(seen.cards, seen.reminders, trial::local_time(kNow + t)).at & 1);
		return at;
	}}};
	measure("判断だけ × 50、" + std::to_string(count) + " 枚", all, 300, [](std::size_t) {});
}

double cpu_micros() {
	timespec t{};
	::clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
	return static_cast<double>(t.tv_sec) * 1e6 + static_cast<double>(t.tv_nsec) / 1e3;
}

//答えを待つ間に、次の一覧を作っておく。人が考える間の代わりに、先の計算が終わるまで待つ (にせの待ち)
void guesses(const std::string& folder, int count) {
	const auto path = folder + "/answer-" + std::to_string(count) + ".db";
	auto db = open_file(path);
	fill(db, count);
	db.exec("UPDATE control_cards SET source_kind = 'actio-triage:2026-12-14'");	//全部、2 択で答えられる物にする
	const hub::Viewer viewer{"admin", true};
	trial::AnswerEdges edges(open_file(path), open_file(path), viewer);
	trial::Followed ahead;
	const auto label = std::to_string(count) + " 枚";
	const auto reopen = [&] { db.exec("UPDATE control_cards SET state = 'open', closed_at = NULL, close_reason = NULL WHERE state = 'closed'"); };
	const auto likely = trial::guess_answers(edges.read()).likely;
	const trial::Answer missed{"card-" + std::to_string(1000000 + 5)};
	const int rounds = count >= 10000 ? 20 : count >= 1000 ? 60 : 200;
	struct Case {
		std::string name;
		bool guess, hit;
		std::vector<double> waits{}, answers{}, cpu{};
	};
	std::vector<Case> cases{{"答えてから作る (今の順)", false, false}, {"先に 3 通り作る: 当たり", true, true}, {"先に 3 通り作る: 外れ", true, false}};
	for (int round = 0; round < rounds; ++round) {
		for (auto& one : cases) {
			reopen();
			const auto cpu = cpu_micros();
			if (one.guess) {
				const auto from = Clock::now();
				edges.wait(ahead);
				one.waits.push_back(micros(from));
				while (!ahead.settled()) std::this_thread::sleep_for(std::chrono::microseconds(200));
			} else {
				const auto from = Clock::now();
				sink = sink + edges.read().cards.size();	//待ち始めに一覧を見せる所は、どれも同じに要る
				one.waits.push_back(micros(from));
			}
			const auto from = Clock::now();
			sink = sink + edges.answer(ahead, one.hit ? likely[static_cast<std::size_t>(round) % likely.size()] : missed, kNow).text.size();
			one.answers.push_back(micros(from));
			one.cpu.push_back(cpu_micros() - cpu);
		}
	}
	//答えに依らない行だけを先に作る形。投機ではなく、外れが無い
	std::vector<double> joins;
	for (int round = 0; round < rounds; ++round) {
		const auto rows = trial::write_rows(edges.read());
		const auto from = Clock::now();
		sink = sink + trial::join_rows(rows, missed).text.size();
		joins.push_back(micros(from));
	}
	const auto middle = [](std::vector<double> times) {
		std::ranges::sort(times);
		return times[times.size() / 2];
	};
	for (const auto& one : cases) {
		auto sorted = one.answers;
		std::ranges::sort(sorted);
		std::printf("| %s | %s | %.1f | %.1f | %.1f | %.1f |\n", label.c_str(), one.name.c_str(), middle(one.answers), sorted[sorted.size() * 99 / 100], middle(one.waits), middle(one.cpu));
	}
	std::printf("| %s | (参考) 行を先に作り、答えの後はつなぐだけ | %.1f | | | |\n", label.c_str(), middle(joins));
	const auto body = trial::follow(edges.read(), missed).text.size();
	std::printf("| %s | 先に作った本文 1 つの大きさ | %zu バイト | | | |\n", label.c_str(), body);
	const auto tally = ahead.tally();
	std::printf("| %s | 計算した数 / 使えた数 | %zu / %zu | | | |\n", label.c_str(), tally.made, tally.used);
	std::fflush(stdout);
}

} // namespace

int main(int words, char** word) {
	if (words < 2) return 2;
	::setenv("TZ", "Asia/Tokyo", 1);
	::tzset();
	const std::string folder = word[1], only = words > 2 ? word[2] : "";
	std::filesystem::create_directories(folder);
	const auto wanted = [&](const char* part) { return only.empty() || only == part; };
	std::printf("| 場面 | 形 | 中央値 µs | 99%% 点 µs | 確保 | DB の文 |\n|---|---|---|---|---|---|\n");
	if (wanted("催促")) for (const int count : {10, 100, 1000, 10000}) reminders_with_db(folder, count);
	if (wanted("判断")) for (const int count : {10, 100, 1000, 10000}) decisions(count);
	if (!wanted("投機")) return 0;
	std::printf("\n| 場面 | 形 | 答えから次の一覧まで µs | 99%% 点 µs | 待ち始めの手間 µs | CPU 全部 µs |\n|---|---|---|---|---|---|\n");
	for (const int count : {10, 100, 1000, 10000}) guesses(folder, count);
}
