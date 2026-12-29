// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 3. 移りの記録
#include "loops/step_store.hpp"

#include <algorithm>
#include <utility>

namespace concordia::loops {

using org::Json;

namespace {

constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	ensure_schema(db);
	return db;
}

Recorded recorded_from(const Json& row) {
	return {row.at("turn").get<std::int64_t>(), row.at("lap").get<std::int64_t>(), row.at("to_step").get<std::string>(), row.at("reason").get<std::string>(), row.at("at").get<std::int64_t>()};
}

struct Pending {
	const Item* item = nullptr;
	std::optional<Recorded> last;
	Recorded next;
};
std::vector<Pending> moved(const Workflow& workflow, const std::vector<Item>& items, const StepStore::Latest& latest, std::int64_t now_ms) {
	std::vector<Pending> out;
	for (const auto& item : items) {
		//段の分からない状態は残さない (「落ちた → 不明 → 再審査」を 1 周と数えそこなわないため)
		if (!workflow.position(item.code)) continue;
		const auto found = latest.find(item.key);
		const auto last = found == latest.end() ? std::nullopt : std::optional(found->second);
		if (auto next = next_record(workflow, last, item, now_ms)) out.push_back({&item, last, std::move(*next)});
	}
	return out;
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "loop_steps",
		"CREATE TABLE loop_steps (workflow TEXT NOT NULL, run_key TEXT NOT NULL, turn INTEGER NOT NULL, project TEXT NOT NULL DEFAULT '', lap INTEGER NOT NULL, from_step TEXT, "
		"to_step TEXT NOT NULL, reason TEXT NOT NULL CHECK (reason IN ('first_seen','advanced','went_back','new_lap','changed')), at INTEGER NOT NULL, "
		"PRIMARY KEY (workflow, run_key, turn)) WITHOUT ROWID;"
		"CREATE INDEX idx_loop_steps_at ON loop_steps(at)");
}

StepStore::StepStore(lapilli::sqlite::Database db) : store_(with_schema(std::move(db)), {"turn", "lap", "at"}) {}

StepStore::Latest StepStore::latest(org::Tx& tx, std::string_view workflow) const {
	Latest out;
	for (const auto& row : tx.query("SELECT run_key, turn, lap, to_step, reason, at FROM loop_steps AS s WHERE workflow=? "
									"AND turn=(SELECT MAX(turn) FROM loop_steps WHERE workflow=s.workflow AND run_key=s.run_key)", {std::string(workflow)})) {
		out.emplace(row.at("run_key").get<std::string>(), recorded_from(row));
	}
	return out;
}

StepStore::Latest StepStore::record(const Workflow& workflow, const std::vector<Item>& items, std::int64_t now_ms) {
	auto known = store_.read([&](org::Tx& tx) { return latest(tx, workflow.id); });
	if (moved(workflow, items, known, now_ms).empty()) return known;
	return store_.write([&](org::Tx& tx) {
		//書く番を取ってから、もう一度読んで決める (同じ DB を見る別のプロセスが先に書いているかもしれない)
		auto rows = latest(tx, workflow.id);
		for (auto& [item, last, next] : moved(workflow, items, rows, now_ms)) {
			tx.exec("INSERT INTO loop_steps (workflow, run_key, turn, project, lap, from_step, to_step, reason, at) VALUES (?,?,?,?,?,?,?,?,?)",
				{std::string(workflow.id), item->key, next.turn, item->project, next.lap, last ? Json(last->step) : Json(nullptr), next.step, next.reason, next.at});
			rows.insert_or_assign(item->key, std::move(next));
		}
		return rows;
	});
}

std::vector<Recorded> StepStore::history(std::string_view workflow, const std::string& key) {
	std::vector<Recorded> out;
	for (const auto& row : store_.read([&](org::Tx& tx) {
			 return tx.query("SELECT turn, lap, to_step, reason, at FROM loop_steps WHERE workflow=? AND run_key=? ORDER BY turn", {std::string(workflow), key});
		 })) out.push_back(recorded_from(row));
	return out;
}

std::vector<PastLap> StepStore::family_laps(std::string_view workflow, const std::string& family) {
	std::vector<Recorded> rows;
	for (const auto& row : store_.read([&](org::Tx& tx) {
			 return tx.query("SELECT turn, lap, to_step, reason, at FROM loop_steps WHERE workflow=? AND substr(run_key, 1, length(?))=? ORDER BY lap, at", {std::string(workflow), family, family});
		 })) rows.push_back(recorded_from(row));
	return past_laps(rows);
}

std::int64_t StepStore::sweep(std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM loop_steps WHERE at < ?", {now_ms - kKeepDays * kDayMs}); });
}

} // namespace concordia::loops
