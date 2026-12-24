// Domain: discord-relay-health
// @spec Discord 配達の停止判定
#include "relay_health/ledgers.hpp"

#include <algorithm>
#include <array>

namespace concordia::relay_health {

namespace {

struct Source {
	Feature feature;
	const char* id;
	const char* label;
	std::vector<const char*> tables;	//全部あるときだけ読む
	//未配達の行: id (rowid)・ts (ms。無ければ null)・channel・unknown (0/1)。?1 は窓の始まり (ms)
	const char* undelivered;
	const char* last_delivered = nullptr;	//最後に届いた時刻 (ms) を ts で返す
};

const std::vector<Source>& sources() {
	static const std::vector<Source> all{
		{Feature::sprints, "sprint-cards", "スプリントの確認カード", {"sprint_dialogues"},
			"SELECT rowid AS id, NULL AS ts, thread_id AS channel, delivery_status = 'unknown' AS unknown FROM sprint_dialogues WHERE delivery_status <> 'delivered' AND ?1 IS NOT NULL "
			"ORDER BY rowid LIMIT 200"},
		{Feature::sprints, "sprint-notices", "スプリントの段階の知らせと結果", {"sprint_dialogues", "sprint_dialogue_notices", "sprint_dialogue_events"},
			"SELECT n.rowid * 2 AS id, NULL AS ts, d.thread_id AS channel, n.intent AS unknown FROM sprint_dialogue_notices n JOIN sprint_dialogues d ON d.id = n.dialogue_id "
			"WHERE n.delivered = 0 AND ?1 IS NOT NULL "
			"UNION ALL SELECT e.rowid * 2 + 1, NULL, d.thread_id, e.intent FROM sprint_dialogue_events e JOIN sprint_dialogues d ON d.id = e.dialogue_id "
			"WHERE e.acknowledgement IS NOT NULL AND e.delivered = 0 ORDER BY id LIMIT 200"},
		//終わって久しいゴールや前の日のカードは数えない
		{Feature::daily_goals, "daily-goal-cards", "デイリーゴールのカード", {"daily_goal_cards", "daily_goals", "daily_goal_days"},
			"SELECT c.rowid AS id, NULL AS ts, c.channel_id AS channel, c.delivery_status = 'unknown' AS unknown FROM daily_goal_cards c "
			"LEFT JOIN daily_goals g ON c.kind = 'goal' AND g.id = c.ref_id LEFT JOIN daily_goal_days d ON c.kind <> 'goal' AND d.business_date = c.ref_id "
			"WHERE (c.delivered_revision < c.revision OR c.delivery_status <> 'delivered') "
			"AND (g.status IN ('confirmed', 'running') OR COALESCE(g.updated_at, d.updated_at) >= ?1) ORDER BY c.rowid LIMIT 200"},
		{Feature::daily_goals, "daily-goal-alerts", "デイリーゴールの確認の知らせ", {"daily_goal_alerts"},
			"SELECT rowid AS id, at AS ts, NULL AS channel, status = 'unknown' AS unknown FROM daily_goal_alerts WHERE status <> 'sent' AND at >= ?1 ORDER BY rowid LIMIT 200"},
		//始めた投稿の ID (snowflake) の時刻で古い物を外す。failed は AI の失敗も含むので数えない (断られた送信はチャンネルの側に出る)
		{Feature::discussion, "discussion-summaries", "チームの議論のまとめ", {"team_discussion_facilitation"},
			"SELECT rowid AS id, NULL AS ts, channel_id AS channel, state <> 'ready' AS unknown FROM team_discussion_facilitation WHERE state IN ('ready', 'sending', 'unknown') "
			"AND (CAST(attempt_through AS INTEGER) >> 22) + 1420070400000 >= ?1 ORDER BY rowid LIMIT 200"},
		{Feature::discussion, "discussion-answers", "チームの議論への返事", {"team_discussion_answer_receipts"},
			"SELECT rowid AS id, attempted_at AS ts, channel_id AS channel, 1 AS unknown FROM team_discussion_answer_receipts WHERE attempted_at >= ?1 AND reply_id IS NULL "
			"ORDER BY attempted_at LIMIT 200",
			"SELECT MAX(attempted_at) AS ts FROM team_discussion_answer_receipts WHERE reply_id IS NOT NULL"},
		//今送る行だけ。同じ部分をやり直すと世代が進み、started_at も新しくなる
		{Feature::discussion, "discussion-daily", "チームの議論の 1 日のまとめ", {"team_discussion_daily_parts"},
			"SELECT rowid AS id, started_at AS ts, channel_id AS channel, 1 AS unknown FROM team_discussion_daily_parts WHERE started_at >= ?1 AND message_id IS NULL ORDER BY started_at LIMIT 200"},
		//やり直しはしない知らせなので、後の物が届いていれば滞りとは見ない
		{Feature::bounty, "bounty-replies", "バグ報告への返事", {"bounty_report_events", "bounty_reports"},
			"SELECT e.id AS id, e.created_at AS ts, CASE WHEN json_valid(r.intake_ref_json) THEN json_extract(r.intake_ref_json, '$.channel_id') END AS channel, 0 AS unknown "
			"FROM bounty_report_events e JOIN bounty_reports r ON r.id = e.report_id "
			"WHERE e.kind = 'notified' AND e.to_value IN ('triage_failed', 'deployed_failed') AND r.intake_platform = 'discord' AND e.created_at >= ?1 ORDER BY e.id LIMIT 200",
			"SELECT MAX(created_at) AS ts FROM bounty_report_events WHERE kind = 'notified' AND to_value IN ('triage_delivered', 'deployed_delivered')"},
		{Feature::management, "management-cards", "CDGD の依頼カード", {"management_requests"},
			"SELECT rowid AS id, updated_at AS ts, NULL AS channel, 0 AS unknown FROM management_requests WHERE delivered_revision < revision AND updated_at >= ?1 ORDER BY updated_at LIMIT 200"},
		{Feature::management, "management-breaker", "遮断の知らせ", {"autonomous_loop_breaker_events"},
			"SELECT id, created_at AS ts, NULL AS channel, 0 AS unknown FROM autonomous_loop_breaker_events WHERE kind = 'trip' AND notified_at IS NULL AND created_at >= ?1 ORDER BY id LIMIT 200"},
		{Feature::review_reports, "review-reports", "審査レポート", {"discord_review_report_receipts"},
			"SELECT rowid AS id, attempted_at AS ts, thread_id AS channel, 1 AS unknown FROM discord_review_report_receipts WHERE state = 'pending' AND attempted_at >= ?1 ORDER BY attempted_at LIMIT 200"},
		{Feature::private_rooms, "private-channels", "報告用のプライベートチャンネル", {"private_channels"},
			"SELECT rowid AS id, created_at AS ts, channel_id AS channel, 0 AS unknown FROM private_channels WHERE status <> 'ready' AND created_at >= ?1 ORDER BY created_at LIMIT 200"},
		//Discord の分だけ (Slack の知らせは送り先の書き方が違う)
		{Feature::knowledge, "knowledge-notices", "ナレッジフローの知らせ", {"knowledge_flow_notifications"},
			"SELECT rowid AS id, NULL AS ts, thread AS channel, state = 'unknown' AS unknown FROM knowledge_flow_notifications WHERE state <> 'sent' AND channel LIKE 'discord:%' "
			"AND ?1 IS NOT NULL ORDER BY rowid LIMIT 200"},
	};
	return all;
}

const std::vector<std::string> kIntegers{"id", "ts", "unknown"};

bool is_id(const std::string& text) { return text.size() >= 17 && text.size() <= 20 && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; }); }

} // namespace

Ledgers::Ledgers(lapilli::sqlite::Database db, std::set<Feature> active) : active_(std::move(active)), store_(std::move(db), kIntegers) {}

std::vector<LedgerReading> Ledgers::read(std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	std::vector<LedgerReading> out;
	const std::vector<Json> since{(now_sec - kWindowSec) * 1000};
	for (const auto& source : sources()) {
		if (!active_.contains(source.feature)) continue;
		LedgerReading reading{source.id, source.label, std::nullopt, {}, std::nullopt, false};
		std::vector<Json> rows;
		const bool present = store_.read([&](org::Tx& tx) {
			if (!std::all_of(source.tables.begin(), source.tables.end(), [&](const char* table) { return tx.has_table(table); })) return false;
			rows = tx.query(source.undelivered, since);
			if (source.last_delivered) {
				const auto last = tx.first(source.last_delivered);
				if (last && !last->at("ts").is_null()) reading.last_delivered_ts = last->at("ts").get<std::int64_t>() / 1000;
			}
			return true;
		});
		if (!present) continue;
		auto& seen = first_seen_[source.id];
		std::map<std::int64_t, std::int64_t> still;
		std::optional<std::int64_t> oldest;
		for (const auto& row : rows) {
			const auto id = row.at("id").get<std::int64_t>();
			std::int64_t ts = 0;
			if (row.at("ts").is_null()) {
				const auto known = seen.find(id);
				ts = still[id] = known == seen.end() ? now_sec : known->second;
			} else {
				ts = row.at("ts").get<std::int64_t>() / 1000;
			}
			reading.undelivered.push_back({id, ts, std::nullopt});
			if (row.at("unknown") == 1) reading.result_unknown = true;
			if (oldest && *oldest <= ts) continue;
			oldest = ts;
			const auto channel = org::text_of(row, "channel");
			reading.channel_id = channel && is_id(*channel) ? channel : std::nullopt;
		}
		seen = std::move(still);
		out.push_back(std::move(reading));
	}
	return out;
}

} // namespace concordia::relay_health
