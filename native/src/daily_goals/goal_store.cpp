// Domain: daily-goal-run
#include "daily_goals/store.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::daily_goals {

namespace {

using org::text_of;
using org::Tx;

constexpr std::string_view kActive = "('confirmed','running')";
constexpr std::int64_t kRetryMs = 60'000;
constexpr long long kErrorLimit = 2000;

std::int64_t int_of(const Json& row, const char* column) {
	const auto it = row.find(column);
	return it != row.end() && it->is_number() ? it->get<std::int64_t>() : 0;
}

//空文字は無い物として読む
std::optional<std::string> filled(const Json& row, const char* column) {
	auto value = text_of(row, column);
	return value && !value->empty() ? value : std::nullopt;
}

//列に置いた JSON。無ければ null、壊れていれば例外
Json json_of(const Json& row, const char* column) {
	const auto text = filled(row, column);
	return text ? lapilli::json::parse(*text) : Json(nullptr);
}

Json number_or_null(const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); }
std::string text(const Json& value) { return lapilli::json::stringify(value); }

Goal goal_from(const Json& row) {
	Goal out;
	out.id = row.at("id").get<std::string>();
	out.date = row.at("date").get<std::string>();
	out.project = row.at("project").get<std::string>();
	out.repo_path = row.at("repo_path").get<std::string>();
	out.goal_text = row.at("goal_text").get<std::string>();
	out.acceptance = strings_from(json_of(row, "acceptance"));
	out.task_ids = strings_from(json_of(row, "actio_task_ids"));
	out.permissions = permissions_from(json_of(row, "permissions"));
	out.confirmed_by = confirmer_from(json_of(row, "confirmed_by"));
	out.confirmed_at = int_of(row, "confirmed_at");
	out.status = row.at("status").get<std::string>();
	out.session_id = filled(row, "session_id");
	out.stop_reason = filled(row, "stop_reason");
	out.stopped_by = filled(row, "stopped_by");
	out.remaining = json_of(row, "remaining");
	out.source_message_id = filled(row, "source_message_id");
	out.progress = json_of(row, "acceptance_progress");
	if (row.at("alert_streak_since").is_number()) out.alert_streak_since = int_of(row, "alert_streak_since");
	out.alert_count = int_of(row, "alert_count");
	out.created_at = int_of(row, "created_at");
	return out;
}

Checkpoint checkpoint_from(const Json& row) {
	Checkpoint out;
	out.id = row.at("id").get<std::string>();
	out.goal_id = row.at("goal_id").get<std::string>();
	out.at = int_of(row, "at");
	out.kind = row.at("kind").get<std::string>();
	out.evidence = evidence_from(json_of(row, "evidence"));
	out.progress = int_of(row, "progress") != 0;
	out.report = text_of(row, "report");
	out.decision = row.at("decision").get<std::string>();
	if (const auto judgment = json_of(row, "judgment"); !judgment.is_null()) out.judgment = judgment_from(judgment);
	return out;
}

Card card_from(const Json& row) {
	return {row.at("id").get<std::string>(), row.at("kind").get<std::string>(), row.at("ref_id").get<std::string>(), int_of(row, "revision"), int_of(row, "delivered_revision"),
		text_of(row, "channel_id"), text_of(row, "message_id"), int_of(row, "intent") != 0, row.at("delivery_status").get<std::string>(), text_of(row, "last_error")};
}

} // namespace

std::int64_t Table::exec(const std::string& sql, const std::vector<Json>& params) {
	return store_.write([&](Tx& tx) { return tx.exec(sql, params); });
}

std::vector<Goal> GoalStore::goals(const std::string& where, const std::vector<Json>& params) {
	std::vector<Goal> out;
	for (const auto& row : store_.read([&](Tx& tx) { return tx.query("SELECT * FROM daily_goals " + where, params); })) out.push_back(goal_from(row));
	return out;
}

std::vector<Card> GoalStore::cards(const std::string& where, const std::vector<Json>& params) {
	std::vector<Card> out;
	for (const auto& row : store_.read([&](Tx& tx) { return tx.query("SELECT * FROM daily_goal_cards " + where, params); })) out.push_back(card_from(row));
	return out;
}

GoalStore::Created GoalStore::create(const Goal& goal) {
	return store_.write([&](Tx& tx) {
		if (goal.source_message_id) {
			if (const auto row = tx.first("SELECT * FROM daily_goals WHERE source_message_id=?", {*goal.source_message_id})) return Created{goal_from(*row), false};
		}
		const auto changed = tx.exec(
			"INSERT INTO daily_goals (id,date,project,repo_path,goal_text,acceptance,actio_task_ids,permissions,confirmed_by,confirmed_at,status,launch_state,source_message_id,"
			"created_at,updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,'running','none',?,?,?) ON CONFLICT DO NOTHING",
			{goal.id, goal.date, goal.project, goal.repo_path, goal.goal_text, text(goal.acceptance), text(goal.task_ids), text(to_json(goal.permissions)),
				text(to_json(goal.confirmed_by)), goal.confirmed_at, org::or_null(goal.source_message_id), goal.created_at, goal.created_at});
		return Created{goal_from(tx.first("SELECT * FROM daily_goals WHERE id=?", {goal.id}).value()), changed == 1};
	});
}

std::optional<Goal> GoalStore::find(const std::string& id) {
	auto rows = goals("WHERE id=?", {id});
	return rows.empty() ? std::nullopt : std::optional(std::move(rows.front()));
}

std::vector<Goal> GoalStore::list(const std::optional<std::string>& date) {
	return date && !date->empty() ? goals("WHERE date=? ORDER BY created_at DESC LIMIT 100", {*date}) : goals("ORDER BY created_at DESC LIMIT 100", {});
}

std::vector<Goal> GoalStore::active() { return goals("WHERE status IN " + std::string(kActive) + " ORDER BY created_at LIMIT 500", {}); }
std::vector<Goal> GoalStore::on_date(const std::string& date) { return goals("WHERE date=? ORDER BY created_at LIMIT 500", {date}); }

void GoalStore::set_progress(const std::string& id, const Json& progress, std::int64_t now) {
	exec("UPDATE daily_goals SET acceptance_progress=?, updated_at=? WHERE id=?", {text(progress), now, id});
}

bool GoalStore::set_alert_state(const std::string& id, const AlertState& expected, const AlertState& next, std::int64_t now) {
	return exec("UPDATE daily_goals SET alert_streak_since=?, alert_count=?, updated_at=? WHERE id=? AND alert_streak_since IS ? AND alert_count=? AND status IN " + std::string(kActive),
			   {number_or_null(next.streak_since), next.count, now, id, number_or_null(expected.streak_since), expected.count}) == 1;
}

bool GoalStore::finish(const std::string& id, const std::string& status, const std::string& reason, const std::optional<std::string>& by, std::int64_t now) {
	return exec("UPDATE daily_goals SET status=?, stop_reason=?, stopped_by=?, remaining=NULL, updated_at=? WHERE id=? AND status IN " + std::string(kActive),
			   {status, reason, org::or_null(by), now, id}) == 1;
}

void GoalStore::add_checkpoint(const Checkpoint& cp) {
	exec("INSERT INTO daily_goal_checkpoints (id,goal_id,at,kind,evidence,progress,report,decision,judgment) VALUES (?,?,?,?,?,?,?,?,?) ON CONFLICT DO NOTHING",
		{cp.id, cp.goal_id, cp.at, cp.kind, text(to_json(cp.evidence)), cp.progress ? 1 : 0, org::or_null(cp.report), cp.decision,
			cp.judgment ? Json(text(to_json(*cp.judgment))) : Json(nullptr)});
}

std::vector<Checkpoint> GoalStore::checkpoints(const std::string& goal_id) {
	std::vector<Checkpoint> out;
	const auto rows = store_.read([&](Tx& tx) { return tx.query("SELECT * FROM daily_goal_checkpoints WHERE goal_id=? ORDER BY at, rowid", {goal_id}); });
	for (const auto& row : rows) out.push_back(checkpoint_from(row));
	return out;
}

std::optional<Checkpoint> GoalStore::last_checkpoint(const std::string& goal_id, bool judged_only) {
	const std::string kinds = judged_only ? " AND kind IN ('judgment','judge_failed','progress','completion')" : "";
	const auto row = store_.read([&](Tx& tx) { return tx.first("SELECT * FROM daily_goal_checkpoints WHERE goal_id=?" + kinds + " ORDER BY at DESC, rowid DESC LIMIT 1", {goal_id}); });
	return row ? std::optional(checkpoint_from(*row)) : std::nullopt;
}

void GoalStore::keep_judging(const Judging& judging) {
	exec("INSERT OR REPLACE INTO daily_goal_judgings (goal_id,at,evidence) VALUES (?,?,?)", {judging.goal_id, judging.at, judging.evidence ? Json(text(to_json(*judging.evidence))) : Json(nullptr)});
}
void GoalStore::forget_judging(const std::string& goal_id) { exec("DELETE FROM daily_goal_judgings WHERE goal_id=?", {goal_id}); }
std::vector<GoalStore::Judging> GoalStore::judgings() {
	std::vector<Judging> out;
	for (const auto& row : store_.read([](Tx& tx) { return tx.query("SELECT * FROM daily_goal_judgings"); })) {
		out.push_back({row.at("goal_id").get<std::string>(), row.at("at").get<std::int64_t>(), row.at("evidence").is_null() ? std::nullopt : std::optional(evidence_from(json_of(row, "evidence")))});
	}
	return out;
}

void GoalStore::add_timeline(const std::string& goal_id, std::int64_t at, const std::string& line) {
	exec("INSERT INTO daily_goal_timeline (goal_id,at,text) VALUES (?,?,?)", {goal_id, at, lapilli::text::js_slice(line, 0, 300)});
}

std::vector<TimelineEntry> GoalStore::timeline(const std::string& goal_id) {
	std::vector<TimelineEntry> out;
	const auto rows = store_.read([&](Tx& tx) { return tx.query("SELECT at, text FROM daily_goal_timeline WHERE goal_id=? ORDER BY id DESC LIMIT 20", {goal_id}); });
	for (const auto& row : rows) out.push_back({int_of(row, "at"), row.at("text").get<std::string>()});
	std::reverse(out.begin(), out.end());
	return out;
}

void GoalStore::touch_card(const std::string& id, const std::string& kind, const std::string& ref_id) {
	exec("INSERT INTO daily_goal_cards (id,kind,ref_id) VALUES (?,?,?) ON CONFLICT(id) DO UPDATE SET revision=daily_goal_cards.revision+1,"
		 "delivery_status=CASE WHEN daily_goal_cards.delivery_status='unknown' THEN 'unknown' ELSE 'pending' END",
		{id, kind, ref_id});
}

std::optional<Card> GoalStore::card(const std::string& id) {
	auto rows = cards("WHERE id=?", {id});
	return rows.empty() ? std::nullopt : std::optional(std::move(rows.front()));
}

std::vector<Card> GoalStore::pending_cards(std::int64_t now) {
	return cards("WHERE delivered_revision<revision AND delivery_status IN ('pending','failed') AND next_attempt_at<=? ORDER BY rowid LIMIT 50", {now});
}

std::vector<Card> GoalStore::unknown_cards() { return cards("WHERE delivery_status='unknown' AND message_id IS NULL AND intent=1 ORDER BY rowid LIMIT 20", {}); }

bool GoalStore::claim_card(const std::string& id, const std::string& channel_id) {
	return exec("UPDATE daily_goal_cards SET intent=1, channel_id=?, delivery_status='unknown' WHERE id=? AND intent=0 AND message_id IS NULL", {channel_id, id}) == 1;
}

void GoalStore::save_card(const std::string& id, std::int64_t revision, const std::string& channel_id, const std::string& message_id) {
	exec("UPDATE daily_goal_cards SET channel_id=?, message_id=?, delivered_revision=MAX(delivered_revision, ?),"
		 "delivery_status=CASE WHEN revision<=? THEN 'delivered' ELSE 'pending' END, last_error=NULL WHERE id=?",
		{channel_id, message_id, revision, revision, id});
}

void GoalStore::card_rejected(const std::string& id, const std::string& error, std::int64_t now) {
	exec("UPDATE daily_goal_cards SET intent=CASE WHEN message_id IS NULL THEN 0 ELSE intent END, delivery_status='failed', last_error=?, next_attempt_at=? WHERE id=?",
		{lapilli::text::js_slice(error, 0, kErrorLimit), now + kRetryMs, id});
}

void GoalStore::card_unknown(const std::string& id, const std::string& error) {
	exec("UPDATE daily_goal_cards SET delivery_status='unknown', last_error=? WHERE id=?", {lapilli::text::js_slice(error, 0, kErrorLimit), id});
}

} // namespace concordia::daily_goals
