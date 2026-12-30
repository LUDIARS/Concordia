// Domain: daily-goal-run
// 下書き・業務日・不調の知らせの表
#include "daily_goals/store.hpp"

#include <lapilli/text.hpp>

namespace concordia::daily_goals {

namespace {

using org::text_of;
using org::Tx;

constexpr std::int64_t kRetryMs = 60'000;
constexpr long long kErrorLimit = 2000;
constexpr long long kAlertLimit = 1500;

std::string text(const Json& value) { return lapilli::json::stringify(value); }
std::string clipped(const std::string& error) { return lapilli::text::js_slice(error, 0, kErrorLimit); }

std::optional<std::string> filled(const Json& row, const char* column) {
	auto value = text_of(row, column);
	return value && !value->empty() ? value : std::nullopt;
}

Draft draft_from(const Json& row) {
	Draft out;
	out.id = row.at("id").get<std::string>();
	out.business_date = row.at("business_date").get<std::string>();
	out.source_message_id = row.at("source_message_id").get<std::string>();
	out.author_user_id = row.at("author_user_id").get<std::string>();
	out.guild_id = row.at("guild_id").get<std::string>();
	out.channel_id = row.at("channel_id").get<std::string>();
	out.thread_id = filled(row, "thread_id");
	out.text_parts = strings_from(lapilli::json::parse(row.at("text_parts").get<std::string>()));
	if (const auto extracted = filled(row, "extracted")) out.extracted = extracted_from(lapilli::json::parse(*extracted));
	out.missing = strings_from(lapilli::json::parse(row.at("missing").get<std::string>()));
	out.status = row.at("status").get<std::string>();
	out.goal_id = filled(row, "goal_id");
	out.created_at = row.at("created_at").get<std::int64_t>();
	out.updated_at = row.at("updated_at").get<std::int64_t>();
	return out;
}

Day day_from(const Json& row) {
	Day out;
	out.business_date = row.at("business_date").get<std::string>();
	out.no_goal_by = filled(row, "no_goal_by");
	if (row.at("no_goal_at").is_number()) out.no_goal_at = row.at("no_goal_at").get<std::int64_t>();
	out.reminder_state = row.at("reminder_state").get<std::string>();
	out.reminder_message_id = filled(row, "reminder_message_id");
	out.summary_title = filled(row, "summary_title");
	out.summary_markdown = filled(row, "summary_markdown");
	out.close_state = row.at("close_state").get<std::string>();
	out.diary_state = row.at("diary_state").get<std::string>();
	out.note_state = row.at("note_state").get<std::string>();
	out.diary_url = filled(row, "diary_url");
	out.note_id = filled(row, "note_id");
	out.note_url = filled(row, "note_url");
	out.error = filled(row, "error");
	out.next_attempt_at = row.at("next_attempt_at").get<std::int64_t>();
	out.updated_at = row.at("updated_at").get<std::int64_t>();
	return out;
}

Alert alert_from(const Json& row) {
	return {row.at("id").get<std::string>(), row.at("goal_id").get<std::string>(), row.at("at").get<std::int64_t>(), row.at("kind").get<std::string>(), row.at("verdict").get<std::string>(),
		row.at("text").get<std::string>(), row.at("mention_user_id").get<std::string>(), row.at("status").get<std::string>(), text_of(row, "message_id"), text_of(row, "last_error")};
}

std::string column_of(JournalTarget target) { return target == JournalTarget::diary ? "diary_state" : "note_state"; }

std::optional<Draft> first_of(std::vector<Draft> rows) { return rows.empty() ? std::nullopt : std::optional(std::move(rows.front())); }

} // namespace

//---- 下書き

std::vector<Draft> DraftStore::drafts(const std::string& where, const std::vector<Json>& params) {
	std::vector<Draft> out;
	for (const auto& row : store_.read([&](Tx& tx) { return tx.query("SELECT * FROM daily_goal_drafts " + where, params); })) out.push_back(draft_from(row));
	return out;
}

Draft DraftStore::create(const Draft& draft) {
	exec("INSERT INTO daily_goal_drafts (id,business_date,source_message_id,author_user_id,guild_id,channel_id,text_parts,created_at,updated_at) VALUES (?,?,?,?,?,?,?,?,?)"
		 " ON CONFLICT DO NOTHING",
		{draft.id, draft.business_date, draft.source_message_id, draft.author_user_id, draft.guild_id, draft.channel_id, text(draft.text_parts), draft.created_at, draft.created_at});
	return by_source(draft.source_message_id).value();
}

std::optional<Draft> DraftStore::find(const std::string& id) { return first_of(drafts("WHERE id=?", {id})); }
std::optional<Draft> DraftStore::by_source(const std::string& message_id) { return first_of(drafts("WHERE source_message_id=?", {message_id})); }
std::optional<Draft> DraftStore::by_thread(const std::string& thread_id) { return first_of(drafts("WHERE thread_id=? ORDER BY created_at DESC LIMIT 1", {thread_id})); }
std::vector<Draft> DraftStore::on_date(const std::string& business_date) { return drafts("WHERE business_date=? ORDER BY created_at", {business_date}); }
std::vector<Draft> DraftStore::unregistered_on(const std::string& business_date) {
	return drafts("WHERE business_date=? AND status IN ('open','expired') ORDER BY created_at", {business_date});
}

std::vector<std::string> DraftStore::open_dates() {
	std::vector<std::string> out;
	for (const auto& row : store_.read([](Tx& tx) { return tx.query("SELECT DISTINCT business_date FROM daily_goal_drafts WHERE status='open'"); })) {
		out.push_back(row.at("business_date").get<std::string>());
	}
	return out;
}

bool DraftStore::save_reading(const std::string& id, const std::vector<std::string>& parts, const std::optional<Extracted>& extracted, const std::vector<std::string>& missing,
	std::int64_t now) {
	return exec("UPDATE daily_goal_drafts SET text_parts=?, extracted=?, missing=?, updated_at=? WHERE id=? AND status='open'",
			   {text(parts), extracted ? Json(text(to_json(*extracted))) : Json(nullptr), text(missing), now, id}) == 1;
}

void DraftStore::save_parts(const std::string& id, const std::vector<std::string>& parts, std::int64_t now) {
	exec("UPDATE daily_goal_drafts SET text_parts=?, updated_at=? WHERE id=? AND status='open'", {text(parts), now, id});
}

void DraftStore::keep_waiting(const Waiting& waiting) {
	exec("INSERT OR REPLACE INTO daily_goal_readings (draft_id,message_id,channel_id,parent_id,received_at) VALUES (?,?,?,?,?)",
		{waiting.draft_id, waiting.message_id, waiting.channel_id, org::or_null(waiting.parent_id), waiting.received_at});
}
void DraftStore::forget_waiting(const std::string& draft_id) { exec("DELETE FROM daily_goal_readings WHERE draft_id=?", {draft_id}); }
std::vector<DraftStore::Waiting> DraftStore::waiting() {
	std::vector<Waiting> out;
	for (const auto& row : store_.read([](Tx& tx) { return tx.query("SELECT * FROM daily_goal_readings ORDER BY received_at, rowid"); })) {
		const auto text_of = [&](const char* column) { return org::text_of(row, column); };
		out.push_back({text_of("draft_id").value(), text_of("message_id").value(), text_of("channel_id").value(), text_of("parent_id"), row.at("received_at").get<std::int64_t>()});
	}
	return out;
}

void DraftStore::set_thread(const std::string& id, const std::string& thread_id, std::int64_t now) {
	exec("UPDATE daily_goal_drafts SET thread_id=COALESCE(thread_id, ?), updated_at=? WHERE id=?", {thread_id, now, id});
}

bool DraftStore::mark_registered(const std::string& id, const std::string& goal_id, std::int64_t now) {
	return exec("UPDATE daily_goal_drafts SET status='registered', goal_id=?, updated_at=? WHERE id=? AND status='open'", {goal_id, now, id}) == 1;
}

std::int64_t DraftStore::expire_on(const std::string& business_date, std::int64_t now) {
	return exec("UPDATE daily_goal_drafts SET status='expired', updated_at=? WHERE business_date=? AND status='open'", {now, business_date});
}

//---- 業務日

Day DayStore::ensure(const std::string& date, std::int64_t now) {
	exec("INSERT INTO daily_goal_days (business_date, updated_at) VALUES (?, ?) ON CONFLICT DO NOTHING", {date, now});
	return find(date).value();
}

std::optional<Day> DayStore::find(const std::string& date) {
	const auto row = store_.read([&](Tx& tx) { return tx.first("SELECT * FROM daily_goal_days WHERE business_date=?", {date}); });
	return row ? std::optional(day_from(*row)) : std::nullopt;
}

std::vector<Day> DayStore::unfinished() {
	std::vector<Day> out;
	const auto rows = store_.read([](Tx& tx) {
		return tx.query("SELECT * FROM daily_goal_days WHERE close_state NOT IN ('posted','skipped') OR diary_state IN ('intent','unknown','unwritten')"
						" OR note_state IN ('intent','unknown','unwritten') ORDER BY business_date LIMIT 60");
	});
	for (const auto& row : rows) out.push_back(day_from(row));
	return out;
}

bool DayStore::record_no_goal(const std::string& date, const std::string& user_id, std::int64_t now) {
	ensure(date, now);
	return exec("UPDATE daily_goal_days SET no_goal_by=?, no_goal_at=?, updated_at=? WHERE business_date=? AND no_goal_at IS NULL", {user_id, now, now, date}) == 1;
}

bool DayStore::claim_reminder(const std::string& date, std::int64_t now) {
	ensure(date, now);
	return exec("UPDATE daily_goal_days SET reminder_state='queued', updated_at=? WHERE business_date=? AND reminder_state='none'", {now, date}) == 1;
}

void DayStore::reminder_posted(const std::string& date, const std::string& message_id, std::int64_t now) {
	exec("UPDATE daily_goal_days SET reminder_state='posted', reminder_message_id=?, updated_at=? WHERE business_date=?", {message_id, now, date});
}

bool DayStore::advance_close(const std::string& date, const std::string& from, const std::string& to, std::int64_t now) {
	return exec("UPDATE daily_goal_days SET close_state=?, updated_at=? WHERE business_date=? AND close_state=?", {to, now, date, from}) == 1;
}

bool DayStore::save_summary(const std::string& date, const std::optional<std::pair<std::string, std::string>>& summary, std::int64_t now) {
	if (!summary) {
		return exec("UPDATE daily_goal_days SET close_state='skipped', diary_state='skipped', note_state='skipped', updated_at=? WHERE business_date=? AND close_state='stopping'", {now, date}) == 1;
	}
	return exec("UPDATE daily_goal_days SET close_state='summarized', summary_title=?, summary_markdown=?, updated_at=? WHERE business_date=? AND close_state='stopping'",
			   {summary->first, summary->second, now, date}) == 1;
}

bool DayStore::claim_journal(const std::string& date, JournalTarget target, std::int64_t now) {
	const auto column = column_of(target);
	return exec("UPDATE daily_goal_days SET " + column + "='intent', updated_at=? WHERE business_date=? AND " + column + " IN ('none','unwritten','unknown','intent')", {now, date}) == 1;
}

void DayStore::journal_written(const std::string& date, JournalTarget target, const std::optional<std::string>& url, const std::optional<std::string>& note_id, std::int64_t now) {
	if (target == JournalTarget::diary) {
		exec("UPDATE daily_goal_days SET diary_state='written', diary_url=COALESCE(?, diary_url), updated_at=? WHERE business_date=?", {org::or_null(url), now, date});
		return;
	}
	exec("UPDATE daily_goal_days SET note_state='written', note_id=COALESCE(?, note_id), note_url=COALESCE(?, note_url), updated_at=? WHERE business_date=?",
		{org::or_null(note_id), org::or_null(url), now, date});
}

void DayStore::journal_failed(const std::string& date, JournalTarget target, const std::string& state, const std::string& error, std::int64_t next_attempt_at, std::int64_t now) {
	exec("UPDATE daily_goal_days SET " + column_of(target) + "=?, error=?, next_attempt_at=?, updated_at=? WHERE business_date=?", {state, clipped(error), next_attempt_at, now, date});
}

bool DayStore::reset_journal(const std::string& date, std::int64_t now) {
	return exec("UPDATE daily_goal_days SET diary_state='none', note_state='none', next_attempt_at=0, error=NULL, updated_at=? WHERE business_date=? AND close_state IN ('journaled','posted')",
			   {now, date}) == 1;
}

//---- 不調の知らせ

std::vector<Alert> AlertStore::alerts(const std::string& where, const std::vector<Json>& params) {
	std::vector<Alert> out;
	for (const auto& row : store_.read([&](Tx& tx) { return tx.query("SELECT * FROM daily_goal_alerts " + where, params); })) out.push_back(alert_from(row));
	return out;
}

void AlertStore::add(const Alert& alert) {
	exec("INSERT INTO daily_goal_alerts (id,goal_id,at,kind,verdict,text,mention_user_id) VALUES (?,?,?,?,?,?,?) ON CONFLICT DO NOTHING",
		{alert.id, alert.goal_id, alert.at, alert.kind, alert.verdict, lapilli::text::js_slice(alert.text, 0, kAlertLimit), alert.mention_user_id});
}

std::vector<Alert> AlertStore::by_goal(const std::string& goal_id) { return alerts("WHERE goal_id=? ORDER BY at, rowid", {goal_id}); }
std::vector<Alert> AlertStore::pending(std::int64_t now) {
	return alerts("WHERE status IN ('pending','failed') AND intent=0 AND next_attempt_at<=? ORDER BY rowid LIMIT 20", {now});
}

bool AlertStore::claim(const std::string& id) {
	return exec("UPDATE daily_goal_alerts SET intent=1, status='unknown' WHERE id=? AND intent=0 AND status IN ('pending','failed')", {id}) == 1;
}
void AlertStore::sent(const std::string& id, const std::string& message_id) {
	exec("UPDATE daily_goal_alerts SET status='sent', message_id=?, last_error=NULL WHERE id=?", {message_id, id});
}
//作られていないとはっきり分かるときだけ、1 分後にやり直せるように戻す
void AlertStore::rejected(const std::string& id, const std::string& error, std::int64_t now) {
	exec("UPDATE daily_goal_alerts SET intent=0, status='failed', last_error=?, next_attempt_at=? WHERE id=? AND message_id IS NULL", {clipped(error), now + kRetryMs, id});
}
void AlertStore::unknown(const std::string& id, const std::string& error) { exec("UPDATE daily_goal_alerts SET status='unknown', last_error=? WHERE id=?", {clipped(error), id}); }

} // namespace concordia::daily_goals
