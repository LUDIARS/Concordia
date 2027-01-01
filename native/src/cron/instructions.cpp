// Domain: agent-instructions
#include "cron/instructions.hpp"

#include "cron/schedule.hpp"
#include "shared/iso_time.hpp"

#include <algorithm>
#include <stdexcept>

namespace concordia::cron {

namespace {

constexpr const char* kInstructions = R"SQL(
CREATE TABLE agent_instructions (
  id             TEXT PRIMARY KEY,
  agent          TEXT NOT NULL,
  type           TEXT NOT NULL,
  title          TEXT NOT NULL,
  body           TEXT NOT NULL,
  params         TEXT NOT NULL DEFAULT '{}',
  status         TEXT NOT NULL CHECK (status IN ('pending', 'acked', 'done', 'failed')),
  created_at     TEXT NOT NULL,
  acked_at       TEXT,
  finished_at    TEXT,
  result_summary TEXT,
  result_detail  TEXT
);
CREATE INDEX idx_agent_instructions_agent_status ON agent_instructions(agent, status, created_at);
)SQL";
constexpr const char* kRequeues = "CREATE TABLE agent_instruction_requeue_counts (jst_date TEXT NOT NULL PRIMARY KEY, count INTEGER NOT NULL);";
constexpr const char* kSweeps = "CREATE TABLE cron_mail_sweeps (dedupe_key TEXT NOT NULL PRIMARY KEY, started_at INTEGER NOT NULL, result TEXT);";
constexpr const char* kDeliveries = R"SQL(
CREATE TABLE cron_agent_deliveries (
  instruction_id TEXT NOT NULL PRIMARY KEY,
  job            TEXT NOT NULL,
  sends          INTEGER NOT NULL,
  last_sent_at   INTEGER NOT NULL,
  settled_at     INTEGER
);
CREATE INDEX idx_cron_agent_deliveries_open ON cron_agent_deliveries(settled_at);
)SQL";

constexpr std::size_t kStoredSummary = 2000;
constexpr std::int64_t kReservationMs = 120'000;	//メールの取り込みにかかる一番長い時間より長い

Json parsed(const Json& text) {
	if (!text.is_string()) return nullptr;
	return lapilli::json::try_parse(text.get<std::string>()).value_or(Json(nullptr));
}
std::optional<Json> find(org::Tx& tx, const std::string& id) { return tx.first("SELECT * FROM agent_instructions WHERE id = ?", {id}); }
std::optional<std::string> id_of_key(org::Tx& tx, const std::string& key) {
	const auto row = tx.first("SELECT id FROM agent_instructions WHERE json_valid(params) AND json_extract(params, '$.dedupe_key') = ? ORDER BY created_at ASC, id ASC LIMIT 1", {key});
	return row ? std::optional(row->at("id").get<std::string>()) : std::nullopt;
}

Json state_json(const Json& row) {
	return Json{{"id", row.at("id")}, {"agent", row.at("agent")}, {"type", row.at("type")}, {"title", row.at("title")}, {"status", row.at("status")}, {"createdAt", row.at("created_at")},
		{"ackedAt", row.at("acked_at")}, {"finishedAt", row.at("finished_at")}, {"resultSummary", row.at("result_summary")}};
}
Json params_of(const Json& row) {
	auto params = parsed(row.at("params"));
	return params.is_null() ? Json::object() : params;
}

void count_requeues(org::Tx& tx, std::int64_t now, std::int64_t count) {
	if (count == 0) return;
	tx.exec("INSERT INTO agent_instruction_requeue_counts (jst_date, count) VALUES (?, ?) ON CONFLICT(jst_date) DO UPDATE SET count = agent_instruction_requeue_counts.count + excluded.count",
		{jst_date(now), count});
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "agent_instructions", kInstructions);
	org::ensure_table(db, "agent_instruction_requeue_counts", kRequeues);
	org::ensure_table(db, "cron_mail_sweeps", kSweeps);
	org::ensure_table(db, "cron_agent_deliveries", kDeliveries);
}

const std::vector<std::string>& integer_columns() {
	static const std::vector<std::string> kColumns = {"sends", "last_sent_at", "settled_at", "started_at", "count"};
	return kColumns;
}

Instructions::Instructions(org::Store& store, std::function<std::int64_t()> now, std::function<std::string()> random) : store_(store), now_(std::move(now)), random_(std::move(random)) {}

Registered Instructions::register_once(const NewInstruction& input) {
	const auto key = input.params.at("dedupe_key").get<std::string>();
	const auto now = now_();
	auto stamp = iso_seconds(now);
	std::erase_if(stamp, [](char c) { return c == '-' || c == ':'; });
	return store_.write([&](org::Tx& tx) -> Registered {
		if (const auto old = id_of_key(tx, key)) return {*old, false};
		for (int attempt = 0; attempt < 5; ++attempt) {
			const auto id = "inst:" + input.agent + ":" + stamp + ":" + random_();
			if (find(tx, id)) continue;
			tx.exec("INSERT INTO agent_instructions (id, agent, type, title, body, params, status, created_at) VALUES (?, ?, 'run_task', ?, ?, ?, 'pending', ?)",
				{id, input.agent, input.title, input.body, lapilli::json::stringify(input.params), iso_seconds(now)});
			if (!input.job.empty()) tx.exec("INSERT INTO cron_agent_deliveries (instruction_id, job, sends, last_sent_at) VALUES (?, ?, 1, ?)", {id, input.job, now});
			return {id, true};
		}
		throw std::runtime_error("instruction id collision");
	});
}

std::optional<std::string> Instructions::find_key(const std::string& dedupe_key) {
	return store_.read([&](org::Tx& tx) { return id_of_key(tx, dedupe_key); });
}

bool Instructions::close_if(const std::string& id, const std::string& summary, bool pending_only) {
	const auto at = iso_seconds(now_());
	const std::string open = pending_only ? "status = 'pending'" : "status IN ('pending', 'acked')";
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE agent_instructions SET status = 'failed', finished_at = ?, result_summary = ?, result_detail = ? WHERE id = ? AND " + open,
			{at, summary, canonical_json(Json{{"closed_by", "concordia"}}), id}) == 1;
	});
}
bool Instructions::close_pending(const std::string& id, const std::string& summary) { return close_if(id, summary, true); }
bool Instructions::close(const std::string& id, const std::string& summary) { return close_if(id, summary, false); }

void Instructions::requeue_stale() {
	const auto now = now_();
	store_.write([&](org::Tx& tx) {
		const auto changed = tx.exec("UPDATE agent_instructions SET status = 'pending', acked_at = NULL WHERE status = 'acked' AND acked_at < ? AND id NOT IN (SELECT instruction_id FROM cron_agent_deliveries)",
			{iso_seconds(now - kAckWaitMs)});
		count_requeues(tx, now, changed);
		return true;
	});
}

std::vector<Json> Instructions::poll(const std::string& agent, const std::string& status, std::int64_t limit) {
	requeue_stale();
	auto rows = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT * FROM agent_instructions WHERE agent = ? AND status = ? ORDER BY created_at ASC, id ASC LIMIT ?", {agent, status, limit});
	});
	for (auto& row : rows) {
		row = Json{{"id", row.at("id")}, {"type", row.at("type")}, {"title", row.at("title")}, {"body", row.at("body")}, {"params", params_of(row)}, {"createdAt", row.at("created_at")}};
	}
	return rows;
}

Answer Instructions::ack(const std::string& id, const std::string& agent) {
	const auto now = iso_seconds(now_());
	return store_.write([&](org::Tx& tx) -> Answer {
		const auto row = find(tx, id);
		if (!row || row->at("agent") != Json(agent)) return {};
		const auto status = row->at("status").get<std::string>();
		if (status == "acked") return {Outcome::duplicate, status, org::text_of(*row, "acked_at").value_or("")};
		if (status != "pending") return {Outcome::conflict, status, ""};
		tx.exec("UPDATE agent_instructions SET status = 'acked', acked_at = ? WHERE id = ?", {now, id});
		return {Outcome::accepted, "acked", now};
	});
}

Answer Instructions::result(const std::string& id, const std::string& agent, const std::string& status, const std::string& summary, const std::optional<Json>& detail) {
	const auto now = iso_seconds(now_());
	const Json stored = clip(summary, kStoredSummary, "");
	const Json extra = detail ? Json(canonical_json(*detail)) : Json(nullptr);
	return store_.write([&](org::Tx& tx) -> Answer {
		const auto row = find(tx, id);
		if (!row || row->at("agent") != Json(agent)) return {};
		const auto current = row->at("status").get<std::string>();
		if (current == "done" || current == "failed") {
			const bool same = current == status && row->at("result_summary") == stored && row->at("result_detail") == extra;
			return {same ? Outcome::duplicate : Outcome::conflict, current, org::text_of(*row, "finished_at").value_or("")};
		}
		tx.exec("UPDATE agent_instructions SET status = ?, finished_at = ?, result_summary = ?, result_detail = ?, acked_at = COALESCE(acked_at, ?) WHERE id = ?", {status, now, stored, extra, now, id});
		return {Outcome::accepted, status, now};
	});
}

std::optional<Json> Instructions::row(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return find(tx, id); });
}
std::optional<Json> Instructions::state(const std::string& id) {
	const auto found = row(id);
	return found ? std::optional(state_json(*found)) : std::nullopt;
}

std::vector<Json> Instructions::history(const std::optional<std::string>& agent, const std::optional<std::string>& status, std::int64_t limit) {
	requeue_stale();
	auto rows = store_.read([&](org::Tx& tx) {
		std::vector<Json> params;
		std::string where = "WHERE 1 = 1";
		if (agent) {
			where += " AND i.agent = ?";
			params.emplace_back(*agent);
		}
		if (status) {
			where += " AND i.status = ?";
			params.emplace_back(*status);
		}
		params.emplace_back(limit);
		return tx.query("SELECT i.*, d.sends, d.last_sent_at FROM agent_instructions i LEFT JOIN cron_agent_deliveries d ON d.instruction_id = i.id " + where + " ORDER BY i.created_at DESC, i.id DESC LIMIT ?", params);
	});
	for (auto& row : rows) {
		auto out = state_json(row);
		out["body"] = row.at("body");
		out["params"] = params_of(row);
		out["resultDetail"] = parsed(row.at("result_detail"));
		//C++ 版だけの欄。定時ジョブの指令の送り直しの様子
		if (!row.at("sends").is_null()) out["delivery"] = Json{{"sends", row.at("sends")}, {"maxSends", kMaxSends}, {"lastSentAt", iso_seconds(row.at("last_sent_at").get<std::int64_t>())}};
		row = std::move(out);
	}
	return rows;
}

std::optional<std::string> Instructions::last_done_summary(const std::string& job) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT result_summary FROM agent_instructions WHERE status = 'done' AND json_valid(params) AND json_extract(params, '$.job') = ? ORDER BY finished_at DESC, id DESC LIMIT 1", {job});
	});
	return row ? org::text_of(*row, "result_summary") : std::nullopt;
}

Redelivered Instructions::redeliver(std::int64_t limit_minutes) {
	const auto now = now_();
	//受領・結果と同じ鍵の中で、今の状態を見てから決める (二重に送らない)
	return store_.write([&](org::Tx& tx) {
		Redelivered out;
		std::int64_t requeued = 0;
		for (const auto& row : tx.query("SELECT i.*, d.sends, d.last_sent_at FROM cron_agent_deliveries d JOIN agent_instructions i ON i.id = d.instruction_id WHERE i.status IN ('pending', 'acked') ORDER BY i.created_at ASC, i.id ASC")) {
			const auto id = row.at("id").get<std::string>();
			Delivery delivery;
			delivery.sends = static_cast<int>(row.at("sends").get<std::int64_t>());
			delivery.last_sent_at = row.at("last_sent_at").get<std::int64_t>();
			if (row.at("status") == Json("acked")) delivery.acked_at = shared::parse_iso_ms(row.at("acked_at").get<std::string>());
			const auto next = judge(delivery, now, limit_minutes);
			if (next == Next::wait) continue;
			if (next == Next::resend) {
				if (delivery.acked_at) ++requeued;
				tx.exec("UPDATE agent_instructions SET status = 'pending', acked_at = NULL WHERE id = ?", {id});
				tx.exec("UPDATE cron_agent_deliveries SET sends = sends + 1, last_sent_at = ? WHERE instruction_id = ?", {now, id});
				++out.resent;
				continue;
			}
			const auto detail = canonical_json(Json{{"closed_by", "concordia"}, {"sends", delivery.sends}});
			tx.exec("UPDATE agent_instructions SET status = 'failed', finished_at = ?, result_summary = ?, result_detail = ? WHERE id = ?", {iso_seconds(now), std::string(kGiveUpSummary), detail, id});
			out.closed.push_back({row, delivery.sends});
		}
		count_requeues(tx, now, requeued);
		return out;
	});
}

std::vector<Json> Instructions::unsettled() {
	return store_.read([](org::Tx& tx) {
		return tx.query("SELECT i.*, d.job, d.sends FROM cron_agent_deliveries d JOIN agent_instructions i ON i.id = d.instruction_id WHERE d.settled_at IS NULL AND i.status IN ('done', 'failed') ORDER BY i.finished_at ASC, i.id ASC LIMIT 20");
	});
}
void Instructions::settle(const std::string& id) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE cron_agent_deliveries SET settled_at = ? WHERE instruction_id = ?", {now_(), id}); });
}

std::int64_t Instructions::purge() {
	return store_.write([&](org::Tx& tx) {
		const auto removed = tx.exec("DELETE FROM agent_instructions WHERE status IN ('done', 'failed') AND finished_at < ?", {iso_seconds(now_() - kRetentionMs)});
		if (removed > 0) tx.exec("DELETE FROM cron_agent_deliveries WHERE instruction_id NOT IN (SELECT id FROM agent_instructions)");
		return removed;
	});
}

std::optional<Json> Instructions::mail_sweep(const std::string& key, const std::function<Json()>& sweep) {
	const auto started = now_();
	const auto finish = [&](const Json& result) {
		return store_.write([&](org::Tx& tx) { return tx.exec("UPDATE cron_mail_sweeps SET result = ? WHERE dedupe_key = ? AND result IS NULL", {lapilli::json::stringify(result), key}); }) == 1;
	};
	const auto read = [&] { return store_.read([&](org::Tx& tx) { return tx.first("SELECT started_at, result FROM cron_mail_sweeps WHERE dedupe_key = ?", {key}); }); };
	const auto stored = [&]() -> std::optional<Json> {
		const auto row = read();
		return row && row->at("result").is_string() ? lapilli::json::try_parse(row->at("result").get<std::string>()) : std::nullopt;
	};
	if (store_.write([&](org::Tx& tx) { return tx.exec("INSERT INTO cron_mail_sweeps (dedupe_key, started_at) VALUES (?, ?) ON CONFLICT DO NOTHING", {key, started}); }) == 1) {
		const auto result = sweep();
		return finish(result) ? result : stored();
	}
	if (auto done = stored()) return done;
	const auto row = read();
	if (!row || started - row->at("started_at").get<std::int64_t>() < kReservationMs) return std::nullopt;
	const Json unknown{{"sweep_status", "unknown"}, {"failure_kind", "interrupted"}};
	return finish(unknown) ? unknown : stored();
}

} // namespace concordia::cron
