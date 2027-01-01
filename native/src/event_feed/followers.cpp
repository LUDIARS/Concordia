// Domain: event-feed
// @spec 出来事の一覧 / 4. 台帳
// 過去の残っている台帳から、増えた分だけを写す。元の表は読むだけ。表が無ければ、その機能を使っていないとみなす。
#include "event_feed/ledger.hpp"

#include "event_feed/turn.hpp"

#include <algorithm>

namespace concordia::event_feed {

namespace {

constexpr std::int64_t kHourMs = 60LL * 60 * 1000;
constexpr std::int64_t kSlackMs = 60'000;	//書いた時刻より遅れて確定した行も拾う
constexpr std::int64_t kLateLoopMs = 7 * 24 * kHourMs;	//元の時刻で残る移りは、止まっていた間の分が遅れて入る
constexpr std::int64_t kBatch = 500;
constexpr std::int64_t kIdleStep = 1000;	//写す物の無い行が、これだけたまったら読み飛ばした所を覚える

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }
std::int64_t number(const Json& row, const char* column) { return row.at(column).is_null() ? 0 : row.at(column).get<std::int64_t>(); }

//カードは今の行しか残らないので、開いている物だけを覚えておき、変わった行と比べる
void follow_cards(Turn& turn) {
	if (!turn.tx.has_table("control_cards")) return;
	const auto seen = turn.number("cards");
	if (!seen) {
		for (const auto& row : turn.tx.query("SELECT id FROM control_cards WHERE state='open'")) turn.set("card:" + text(row, "id"), "open");
		turn.set("cards", std::to_string(turn.largest("control_cards", "updated_at")));
		return;
	}
	const auto from = *seen - kSlackMs;
	auto last = *seen;
	for (const auto& row : turn.tx.query("SELECT id, state, raised_at, closed_at, close_reason, discarded_at, discard_reason, created_at, updated_at FROM control_cards WHERE updated_at>=? ORDER BY updated_at, id", {from})) {
		last = std::max(last, number(row, "updated_at"));
		const auto id = text(row, "id");
		const bool was_open = turn.mark("card:" + id).has_value();
		Event event{.key = {}, .kind = {}, .origin = Origin::cards, .at = 0, .exact = true, .site = {}, .project = {}, .subject = id, .detail = Json::object()};
		if (text(row, "state") == "open") {
			if (was_open) continue;
			event.kind = "card.raised";
			const auto created = number(row, "created_at");
			event.key = event.kind + "/" + id + "/" + std::to_string(created);
			event.at = std::max(number(row, "raised_at"), turn.cutoff);
			//前からあるカードに印が無いのは、閉じていたから
			if (created < from || !turn.add(event)) {
				event.at = number(row, "updated_at");
				event.key = event.kind + "/" + id + "/" + std::to_string(event.at);
				event.detail["reopened"] = true;
				turn.add(event);
			}
			turn.set("card:" + id, "open");
			continue;
		}
		const bool discarded = text(row, "state") == "discarded";
		event.at = number(row, discarded ? "discarded_at" : "closed_at");
		if (!was_open && (event.at < from || event.at <= turn.born)) continue;
		event.kind = "card.closed";
		event.key = event.kind + "/" + id + "/" + std::to_string(event.at);
		event.detail["discarded"] = discarded;
		if (const auto reason = plain_word(org::text_of(row, discarded ? "discard_reason" : "close_reason"))) event.detail["reason"] = *reason;
		turn.add(event);
		if (was_open) turn.drop("card:" + id);
	}
	if (last != *seen) turn.set("cards", std::to_string(last));
}

void follow_loops(Turn& turn) {
	if (!turn.tx.has_table("loop_steps")) return;
	//段の並びや、どのワークフローかは見ない。元の名前のまま写す
	for (const auto& row : turn.tx.query("SELECT workflow, run_key, turn, project, lap, from_step, to_step, reason, at FROM loop_steps AS s WHERE at>=? AND reason<>'first_seen' "
										 "AND NOT EXISTS (SELECT 1 FROM event_feed WHERE event_key='loop.moved/'||s.workflow||'/'||s.run_key||'/'||s.turn) ORDER BY at, workflow, run_key, turn LIMIT ?",
			 {std::max({turn.born, turn.cutoff, turn.now - kLateLoopMs}), kBatch})) {
		turn.add({.key = "loop.moved/" + text(row, "workflow") + "/" + text(row, "run_key") + "/" + std::to_string(number(row, "turn")), .kind = "loop.moved", .origin = Origin::loops, .at = number(row, "at"), .exact = true, .site = {},
			.project = text(row, "project"), .subject = text(row, "run_key"),
			.detail = {{"workflow", text(row, "workflow")}, {"from", org::or_null(org::text_of(row, "from_step"))}, {"to", text(row, "to_step")}, {"reason", text(row, "reason")}, {"lap", number(row, "lap")}}});
	}
}

//続き番号のある表を、覚えた所から読む。wanted に当たる行が無ければ、覚える所はたまってから進める
template <class F>
void tail(Turn& turn, const std::string& name, const std::string& table, const std::string& time_column, const std::string& sql, F&& each) {
	if (!turn.tx.has_table(table)) return;
	const auto kept = turn.number(name);
	const auto seen = kept ? *kept : turn.largest(table, "id", time_column + "<?", {turn.born});
	const auto rows = turn.tx.query(sql + " ORDER BY t.id LIMIT ?", {seen, kBatch});
	for (const auto& row : rows) each(row);
	const auto end = static_cast<std::int64_t>(rows.size()) == kBatch ? number(rows.back(), "row_id") : turn.largest(table, "id");
	if (!kept || (end > seen && (!rows.empty() || end - seen >= kIdleStep))) turn.set(name, std::to_string(std::max(seen, end)));
}

void follow_hooks(Turn& turn) {
	tail(turn, "hooks", "nexus_hook_events", "received_at", "SELECT t.id AS row_id, t.site_id, t.event_id, t.run_id, t.hook, t.event, t.decision, t.tool, t.reason_code, t.project_key, t.occurred_at FROM nexus_hook_events t WHERE t.id>? AND t.decision IN ('deny','warn')",
		[&](const Json& row) {
			const auto kind = text(row, "decision") == "deny" ? "guard.denied" : "guard.warned";
			turn.add({.key = std::string(kind) + "/" + text(row, "site_id") + "/" + text(row, "event_id"), .kind = kind, .origin = Origin::hooks, .at = number(row, "occurred_at"), .exact = true, .site = text(row, "site_id"), .project = org::text_of(row, "project_key"),
				.subject = text(row, "run_id"), .detail = {{"hook", text(row, "hook")}, {"event", text(row, "event")}, {"tool", org::or_null(org::text_of(row, "tool"))}, {"rule", org::or_null(org::text_of(row, "reason_code"))}}});
		});
}

//クラウドで 1 回だけ動かす走行。鍵を届け出た時を始まりとする。始まっていない物の取り消しや期限切れは出さない
void follow_cloud(Turn& turn) {
	if (!turn.tx.has_table("session_run_requests")) return;
	tail(turn, "cloud", "session_run_events", "at", "SELECT t.id AS row_id, t.request_id, t.at, t.kind, r.workflow_id, r.service, r.operation FROM session_run_events t JOIN session_run_requests r ON r.request_id=t.request_id "
		"WHERE t.id>? AND t.kind IN ('claimed','succeeded','failed','cancelled','expired','unknown') AND EXISTS (SELECT 1 FROM session_run_events b WHERE b.request_id=t.request_id AND b.kind='claimed' AND b.id<=t.id)",
		[&](const Json& row) {
			const auto state = text(row, "kind");
			const std::string kind = state == "claimed" ? "session.started" : state == "unknown" ? "session.lost" : "session.ended";
			Json detail{{"workflow", text(row, "workflow_id")}, {"service", text(row, "service")}, {"operation", text(row, "operation")}};
			if (kind == "session.ended") detail["result"] = state;
			turn.add({.key = kind + "/cloud/" + std::to_string(number(row, "row_id")), .kind = kind, .origin = Origin::cloud, .at = number(row, "at"), .exact = true, .site = {}, .project = {}, .subject = text(row, "request_id"), .detail = std::move(detail)});
		});
}

void follow_github(Turn& turn) {
	if (!turn.tx.has_table("pr_records")) return;
	//pr_records の時刻は秒
	for (const auto& row : turn.tx.query("SELECT repo_origin, number, title, base_branch, merged_at, updated_at FROM pr_records AS p WHERE state='merged' AND COALESCE(merged_at, updated_at)>=? "
										 "AND NOT EXISTS (SELECT 1 FROM event_feed WHERE event_key='pr.merged/github/'||p.repo_origin||'#'||p.number) ORDER BY COALESCE(merged_at, updated_at), repo_origin, number LIMIT ?",
			 {(std::max(turn.born, turn.cutoff) + 999) / 1000, kBatch})) {
		const auto repository = text(row, "repo_origin");
		const auto id = repository + "#" + std::to_string(number(row, "number"));
		const bool exact = !row.at("merged_at").is_null();
		turn.add({.key = "pr.merged/github/" + id, .kind = "pr.merged", .origin = Origin::github, .at = number(row, exact ? "merged_at" : "updated_at") * 1000, .exact = exact, .site = {}, .project = repository_name(repository), .subject = id,
			.detail = {{"repository", repository}, {"number", number(row, "number")}, {"base", org::or_null(org::text_of(row, "base_branch"))}, {"title", org::or_null(safe_title(text(row, "title")))}}});
	}
}

} // namespace

const std::vector<Ledger::Follower>& Ledger::followers() {
	static const std::vector<Follower> kAll = {
		{Origin::cards, follow_cards}, {Origin::loops, follow_loops}, {Origin::hooks, follow_hooks},
		{Origin::cloud, follow_cloud}, {Origin::github, follow_github}};
	return kAll;
}

} // namespace concordia::event_feed
