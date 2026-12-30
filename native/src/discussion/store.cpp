// Domain: team-discussion-conversation
#include "discussion/store.hpp"

#include <lapilli/crypto.hpp>

#include <array>
#include <stdexcept>

namespace concordia::discussion {

namespace {

constexpr std::int64_t kReplyCooldownMs = 60'000;

struct Table {
	const char* name;
	const char* ddl;
};
//TS 版の移行 163・164・165・167・168・169 を当てた後の形
constexpr std::array<Table, 7> kTables = {{
	{"team_discussion_messages", "CREATE TABLE team_discussion_messages(team_id TEXT NOT NULL REFERENCES teams(id) ON DELETE CASCADE,channel_id TEXT NOT NULL,message_id TEXT NOT NULL,"
								 "author_id TEXT NOT NULL,content TEXT NOT NULL,revision INTEGER NOT NULL,guild_id TEXT,surface_id TEXT,created_at INTEGER,"
								 "attachments_json TEXT NOT NULL DEFAULT '[]',PRIMARY KEY(team_id,message_id));"
								 "CREATE INDEX team_discussion_message_history ON team_discussion_messages(guild_id, team_id, channel_id, length(message_id), message_id)"},
	{"team_discussion_facilitation", "CREATE TABLE team_discussion_facilitation(guild_id TEXT NOT NULL,team_id TEXT NOT NULL REFERENCES teams(id) ON DELETE CASCADE,channel_id TEXT NOT NULL,"
									 "surface_id TEXT NOT NULL,current_summary TEXT NOT NULL DEFAULT '',delivered_through TEXT NOT NULL DEFAULT '',evaluated_through TEXT NOT NULL DEFAULT '',"
									 "attempt_through TEXT NOT NULL,state TEXT NOT NULL CHECK (state IN ('running', 'ready', 'sending', 'done', 'unknown', 'failed')),delta TEXT,"
									 "proposed_summary TEXT,receipt_ids TEXT NOT NULL DEFAULT '[]',PRIMARY KEY(guild_id, team_id, channel_id))"},
	{"team_discussion_link_cache", "CREATE TABLE team_discussion_link_cache(team_id TEXT NOT NULL,message_id TEXT NOT NULL,url_hash TEXT NOT NULL,"
								   "status TEXT NOT NULL CHECK (status IN ('read', 'unverified')),value TEXT NOT NULL,PRIMARY KEY(team_id, message_id, url_hash),"
								   "FOREIGN KEY(team_id, message_id) REFERENCES team_discussion_messages(team_id, message_id) ON DELETE CASCADE)"},
	{"team_discussion_daily_ranges", "CREATE TABLE team_discussion_daily_ranges(guild_id TEXT NOT NULL,team_id TEXT NOT NULL REFERENCES teams(id) ON DELETE CASCADE,channel_id TEXT NOT NULL,"
									 "day TEXT NOT NULL,through_id TEXT NOT NULL,delta TEXT NOT NULL,PRIMARY KEY(guild_id, team_id, channel_id, day, through_id))"},
	{"team_discussion_daily_parts", "CREATE TABLE team_discussion_daily_parts(guild_id TEXT NOT NULL,team_id TEXT NOT NULL REFERENCES teams(id) ON DELETE CASCADE,channel_id TEXT NOT NULL,"
									"day TEXT NOT NULL,part INTEGER NOT NULL,notice_id TEXT NOT NULL,generation INTEGER NOT NULL,started_at INTEGER NOT NULL,message_id TEXT,"
									"PRIMARY KEY(guild_id, team_id, channel_id, day, part, notice_id))"},
	{"team_discussion_answer_receipts", "CREATE TABLE team_discussion_answer_receipts(message_id TEXT PRIMARY KEY,channel_id TEXT NOT NULL,"
										"team_id TEXT NOT NULL REFERENCES teams(id) ON DELETE CASCADE,attempted_at INTEGER,reply_id TEXT);"
										"CREATE INDEX idx_team_discussion_answer_channel_attempt ON team_discussion_answer_receipts(channel_id, attempted_at) WHERE attempted_at IS NOT NULL"},
	//TS 版には無い
	{"team_discussion_answer_waiting", "CREATE TABLE team_discussion_answer_waiting(message_id TEXT PRIMARY KEY,text_sha256 TEXT NOT NULL,received_at INTEGER NOT NULL,audience TEXT)"},
}};

Json receipts_json(const std::vector<std::string>& ids) { return Json(lapilli::json::stringify(Json(ids))); }

std::string text_at(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }

} // namespace

void ensure_discussion_schema(lapilli::sqlite::Database& db) {
	for (const auto& table : kTables) org::ensure_table(db, table.name, table.ddl);
}

std::vector<std::string> integer_columns() {
	return {"revision", "created_at", "attempted_at", "generation", "started_at", "part", "last_post_at", "attempt_at", "article_id", "received_at"};
}

std::optional<std::string> DiscussionStore::owner_of(const std::string& surface_id, const std::optional<std::string>& category_id) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT s.team_id, s.surface FROM team_surfaces s JOIN teams t ON t.id=s.team_id WHERE s.channel_id=? AND t.discord_category_id=?",
			{surface_id, org::or_null(category_id)});
	});
	return row && is_discussion_surface(text_at(*row, "surface")) ? org::text_of(*row, "team_id") : std::nullopt;
}

std::optional<std::string> DiscussionStore::notice_owner_of(const std::string& channel_id, const std::optional<std::string>& category_id) {
	if (!category_id) return std::nullopt;
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT t.id, t.discord_category_id FROM teams t JOIN team_surfaces s ON s.team_id=t.id WHERE s.channel_id=?", {channel_id});
	});
	return row && org::text_of(*row, "discord_category_id") == category_id ? org::text_of(*row, "id") : std::nullopt;
}

std::optional<std::string> DiscussionStore::notice_channel(const std::string& team_id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT channel_id FROM team_surfaces WHERE team_id=? AND surface='AI通知'", {team_id}); });
	return row ? org::text_of(*row, "channel_id") : std::nullopt;
}

bool DiscussionStore::owns_team(const std::string& team_id) {
	return store_.read([&](org::Tx& tx) { return tx.first("SELECT id FROM teams WHERE id=? AND subsidiary_id IS NULL", {team_id}); }).has_value();
}

std::vector<std::string> DiscussionStore::teams() {
	std::vector<std::string> out;
	for (const auto& row : store_.read([](org::Tx& tx) { return tx.query("SELECT id FROM teams WHERE subsidiary_id IS NULL ORDER BY name"); })) out.push_back(text_at(row, "id"));
	return out;
}

std::vector<std::string> DiscussionStore::discussion_channels(const std::string& team_id) {
	std::vector<std::string> out;
	for (const auto& row : store_.read([&](org::Tx& tx) { return tx.query("SELECT surface, channel_id FROM team_surfaces WHERE team_id=?", {team_id}); })) {
		if (is_discussion_surface(text_at(row, "surface"))) out.push_back(text_at(row, "channel_id"));
	}
	return out;
}

bool DiscussionStore::is_claimed_elsewhere(const std::string& channel_id) {
	return store_.read([&](org::Tx& tx) {
		if (tx.has_table("hideouts") && tx.first("SELECT id FROM hideouts WHERE guild_id=? AND channel_id=?", {guild_id_, channel_id})) return true;
		return tx.has_table("knowledge_flow_channels") &&
			   tx.first("SELECT channel FROM knowledge_flow_channels WHERE platform='discord' AND team=? AND channel=?", {guild_id_, channel_id}).has_value();
	});
}

void DiscussionStore::save_post(const std::string& team_id, const std::string& surface_id, const Post& post) {
	store_.write([&](org::Tx& tx) {
		return tx.exec(R"(INSERT INTO team_discussion_messages(
    team_id, channel_id, message_id, author_id, content, revision, guild_id, surface_id, created_at, attachments_json)
    VALUES(?,?,?,?,?,?,?,?,?,?) ON CONFLICT(team_id,message_id) DO UPDATE SET
      guild_id=excluded.guild_id,surface_id=excluded.surface_id,created_at=excluded.created_at,
      content=CASE WHEN excluded.revision >= team_discussion_messages.revision THEN excluded.content ELSE team_discussion_messages.content END,
      attachments_json=CASE WHEN excluded.revision >= team_discussion_messages.revision
        THEN excluded.attachments_json ELSE team_discussion_messages.attachments_json END,
      revision=max(team_discussion_messages.revision, excluded.revision))",
			{team_id, post.channel_id, post.id, post.author_id, post.content, post.edited_at.value_or(post.created_at), guild_id_, surface_id, post.created_at,
				lapilli::json::stringify(post.attachments)});
	});
}

std::vector<Candidate> DiscussionStore::candidates() {
	return store_.read([&](org::Tx& tx) {
		const auto rows = tx.query(R"(
      WITH posts AS (
        SELECT m.guild_id, m.team_id, m.channel_id, m.surface_id, m.message_id, m.created_at, row_number() OVER (
          PARTITION BY m.team_id, m.channel_id ORDER BY length(m.message_id) DESC, m.message_id DESC
        ) AS rank
        FROM team_discussion_messages m
        JOIN teams t ON t.id = m.team_id
        JOIN team_surfaces s ON s.team_id = m.team_id AND s.channel_id = m.surface_id
        WHERE m.guild_id = ? AND t.subsidiary_id IS NULL AND m.created_at IS NOT NULL
      )
      SELECT p.team_id, p.channel_id, p.surface_id,
        CASE WHEN f.state = 'ready' THEN f.attempt_through ELSE p.message_id END AS latest_id,
        p.created_at AS last_post_at, coalesce(f.current_summary, '') AS current_summary,
        coalesce(f.evaluated_through, '') AS evaluated_through, f.attempt_through AS previous_attempt,
        CASE WHEN f.state = 'ready' THEN 'ready' ELSE 'pending' END AS state,
        f.delta, f.proposed_summary, coalesce(f.receipt_ids, '[]') AS receipt_ids,
        CASE WHEN f.state = 'failed' THEN f.attempt_through ELSE coalesce(f.evaluated_through, '') END AS next_after,
        (SELECT m.created_at FROM team_discussion_messages m
          WHERE m.team_id=p.team_id AND m.guild_id=p.guild_id AND m.channel_id=p.channel_id
            AND m.message_id=f.attempt_through) AS attempt_at
      FROM posts p
      LEFT JOIN team_discussion_facilitation f USING (guild_id, team_id, channel_id)
      WHERE p.rank = 1 AND (f.surface_id IS NULL OR f.surface_id = p.surface_id)
        AND (f.state IS NULL OR f.state = 'ready'
          OR (f.state IN ('done', 'failed') AND (length(p.message_id), p.message_id) >
              (length(f.attempt_through), f.attempt_through)))
      ORDER BY CASE WHEN f.state = 'ready' THEN 1 ELSE 0 END DESC, p.created_at, p.message_id)",
			{guild_id_});
		std::vector<Candidate> out;
		for (const auto& row : rows) {
			Candidate job;
			job.team_id = text_at(row, "team_id");
			job.channel_id = text_at(row, "channel_id");
			job.surface_id = text_at(row, "surface_id");
			job.latest_id = text_at(row, "latest_id");
			job.last_post_at = row.at("last_post_at").get<std::int64_t>();
			job.current_summary = text_at(row, "current_summary");
			job.evaluated_through = text_at(row, "evaluated_through");
			job.previous_attempt = org::text_of(row, "previous_attempt");
			job.ready = row.at("state") == "ready";
			job.delta = org::text_of(row, "delta");
			job.proposed_summary = org::text_of(row, "proposed_summary");
			job.receipt_ids = lapilli::json::parse(text_at(row, "receipt_ids")).get<std::vector<std::string>>();
			if (job.ready) {
				job.day = discussion_day(row.at("attempt_at").is_null() ? job.last_post_at : row.at("attempt_at").get<std::int64_t>());
				out.push_back(std::move(job));
				continue;
			}
			//まだ見ていない一番古い投稿の日の中だけを、1 回の判定の範囲にする
			const auto first = tx.first(R"(SELECT created_at FROM team_discussion_messages
        WHERE guild_id=?1 AND team_id=?2 AND channel_id=?3 AND surface_id=?4
          AND created_at IS NOT NULL AND (length(message_id), message_id) > (length(?5), ?5)
        ORDER BY length(message_id), message_id LIMIT 1)",
				{guild_id_, job.team_id, job.channel_id, job.surface_id, text_at(row, "next_after")});
			if (!first) continue;
			job.day = discussion_day(first->at("created_at").get<std::int64_t>());
			const auto last = tx.first(R"(SELECT message_id FROM team_discussion_messages
        WHERE guild_id=? AND team_id=? AND channel_id=? AND surface_id=?
          AND created_at >= ? AND created_at < ?
        ORDER BY length(message_id) DESC, message_id DESC LIMIT 1)",
				{guild_id_, job.team_id, job.channel_id, job.surface_id, job.day.start, job.day.end});
			job.latest_id = text_at(last.value(), "message_id");
			out.push_back(std::move(job));
		}
		return out;
	});
}

bool DiscussionStore::claim(const Candidate& job) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec(R"(INSERT INTO team_discussion_facilitation(guild_id, team_id, channel_id, surface_id, attempt_through, state)
      SELECT ?1, ?2, ?3, ?4, ?5, 'running'
      WHERE NOT EXISTS (
        SELECT 1 FROM team_discussion_messages
        WHERE guild_id=?1 AND team_id=?2 AND channel_id=?3 AND surface_id=?4
          AND created_at >= ?6 AND created_at < ?7
          AND (length(message_id), message_id) > (length(?5), ?5))
      ON CONFLICT(guild_id, team_id, channel_id) DO UPDATE SET state='running',
        attempt_through=excluded.attempt_through, delta=NULL, proposed_summary=NULL, receipt_ids='[]'
      WHERE team_discussion_facilitation.state IN ('done', 'failed')
        AND team_discussion_facilitation.attempt_through IS NOT DISTINCT FROM ?8)",
			{guild_id_, job.team_id, job.channel_id, job.surface_id, job.latest_id, job.day.start, job.day.end, org::or_null(job.previous_attempt)});
	}) == 1;
}

std::vector<StoredPost> DiscussionStore::posts(const Candidate& job) {
	std::vector<StoredPost> out;
	for (const auto& row : store_.read([&](org::Tx& tx) {
			return tx.query(R"(SELECT message_id, content, attachments_json FROM team_discussion_messages
      WHERE guild_id=?1 AND team_id=?2 AND channel_id=?3 AND surface_id=?4
        AND created_at >= ?5 AND created_at < ?6
        AND (length(message_id), message_id) > (length(?7), ?7)
        AND (length(message_id), message_id) <= (length(?8), ?8)
      ORDER BY length(message_id), message_id)",
				{guild_id_, job.team_id, job.channel_id, job.surface_id, job.day.start, job.day.end, job.evaluated_through, job.latest_id});
		})) {
		out.push_back({text_at(row, "message_id"), text_at(row, "content"), text_at(row, "attachments_json")});
	}
	return out;
}

void DiscussionStore::save_decision(const Candidate& job, const std::optional<Decision>& decision) {
	const bool diff = decision && decision->has_diff;
	store_.write([&](org::Tx& tx) {
		return tx.exec(R"(UPDATE team_discussion_facilitation SET state=?1, delta=?2, proposed_summary=?3,
        evaluated_through=CASE WHEN ?1='done' THEN ?4 ELSE evaluated_through END
      WHERE guild_id=?5 AND team_id=?6 AND channel_id=?7 AND attempt_through=?4 AND state='running')",
			{!decision ? "failed" : diff ? "ready" : "done", diff ? Json(decision->summary) : Json(nullptr), diff ? Json(decision->current_summary) : Json(nullptr), job.latest_id,
				guild_id_, job.team_id, job.channel_id});
	});
}

bool DiscussionStore::claim_delivery(const Candidate& job) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE team_discussion_facilitation SET state='sending' WHERE guild_id=? AND team_id=? AND channel_id=? AND attempt_through=? AND state='ready' AND receipt_ids=?",
			{guild_id_, job.team_id, job.channel_id, job.latest_id, receipts_json(job.receipt_ids)});
	}) == 1;
}

void DiscussionStore::save_delivery(const Candidate& job, const std::optional<Receipt>& receipt, bool checkpoint, const char* state) {
	auto ids = job.receipt_ids;
	if (receipt) ids.push_back(receipt->id);
	store_.write([&](org::Tx& tx) {
		return tx.exec(R"(UPDATE team_discussion_facilitation SET state=?1, receipt_ids=?2,
        current_summary=coalesce(?3,current_summary),
        delivered_through=coalesce(?4,delivered_through),
        evaluated_through=coalesce(?4,evaluated_through)
      WHERE guild_id=?5 AND team_id=?6 AND channel_id=?7 AND attempt_through=?8 AND state='sending')",
			{state, receipts_json(ids), checkpoint ? org::or_null(job.proposed_summary) : Json(nullptr), checkpoint ? Json(job.latest_id) : Json(nullptr), guild_id_, job.team_id,
				job.channel_id, job.latest_id});
	});
}

void DiscussionStore::recover(bool keep_running) {
	store_.write([&](org::Tx& tx) {
		return tx.exec(R"(UPDATE team_discussion_facilitation AS f SET state=CASE
        WHEN state='running' THEN 'failed'
        WHEN EXISTS (SELECT 1 FROM team_discussion_daily_ranges d WHERE d.guild_id=f.guild_id
          AND d.team_id=f.team_id AND d.channel_id=f.channel_id AND d.through_id=f.attempt_through) THEN 'ready'
        ELSE 'unknown' END
      WHERE guild_id=? AND (state='sending' OR (state='running' AND ?=0))
        AND EXISTS (SELECT 1 FROM teams t WHERE t.id=team_id AND t.subsidiary_id IS NULL))",
			{guild_id_, keep_running ? 1 : 0});
	});
}

std::vector<Candidate> DiscussionStore::running() {
	std::vector<Candidate> out;
	for (const auto& row : store_.read([&](org::Tx& tx) {
			return tx.query(R"(SELECT f.team_id, f.channel_id, f.surface_id, f.attempt_through, f.current_summary, f.evaluated_through, m.created_at
      FROM team_discussion_facilitation f JOIN teams t ON t.id=f.team_id
      JOIN team_discussion_messages m ON m.guild_id=f.guild_id AND m.team_id=f.team_id AND m.channel_id=f.channel_id AND m.message_id=f.attempt_through
      WHERE f.guild_id=? AND f.state='running' AND t.subsidiary_id IS NULL ORDER BY m.created_at, m.message_id)",
				{guild_id_});
		})) {
		Candidate job;
		job.team_id = text_at(row, "team_id");
		job.channel_id = text_at(row, "channel_id");
		job.surface_id = text_at(row, "surface_id");
		job.latest_id = text_at(row, "attempt_through");
		job.last_post_at = row.at("created_at").get<std::int64_t>();
		job.current_summary = text_at(row, "current_summary");
		job.evaluated_through = text_at(row, "evaluated_through");
		job.day = discussion_day(job.last_post_at);
		out.push_back(std::move(job));
	}
	return out;
}

bool DiscussionStore::has_daily_range(const Candidate& job) {
	return store_.read([&](org::Tx& tx) {
		return tx.first("SELECT day FROM team_discussion_daily_ranges WHERE guild_id=? AND team_id=? AND channel_id=? AND day=? AND through_id=?",
			{guild_id_, job.team_id, job.channel_id, job.day.date, job.latest_id});
	}).has_value();
}

std::string DiscussionStore::accumulate(const DailyKey& range, const std::string& delta) {
	return store_.write([&](org::Tx& tx) {
		tx.exec("INSERT INTO team_discussion_daily_ranges (guild_id,team_id,channel_id,day,through_id,delta) VALUES (?,?,?,?,?,?) ON CONFLICT DO NOTHING",
			{guild_id_, range.team_id, range.channel_id, range.day, range.through, delta});
		std::string out;
		for (const auto& row : tx.query(R"(SELECT delta FROM team_discussion_daily_ranges
      WHERE guild_id=?1 AND team_id=?2 AND channel_id=?3 AND day=?4
        AND (length(through_id), through_id) <= (length(?5), ?5)
      ORDER BY length(through_id), through_id)",
				 {guild_id_, range.team_id, range.channel_id, range.day, range.through})) {
			if (!out.empty()) out += "\n\n";
			out += text_at(row, "delta");
		}
		return out;
	});
}

void DiscussionStore::discard(const DailyKey& range) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("DELETE FROM team_discussion_daily_ranges WHERE guild_id=? AND team_id=? AND channel_id=? AND day=? AND through_id=?",
			{guild_id_, range.team_id, range.channel_id, range.day, range.through});
	});
}

std::optional<DailyPart> DiscussionStore::part(const DailyKey& key) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT generation, started_at, message_id FROM team_discussion_daily_parts WHERE guild_id=? AND team_id=? AND channel_id=? AND day=? AND part=? AND notice_id=?",
			{guild_id_, key.team_id, key.channel_id, key.day, key.part, key.notice_id});
	});
	if (!row) return std::nullopt;
	return DailyPart{row->at("generation").get<std::int64_t>(), row->at("started_at").get<std::int64_t>(), org::text_of(*row, "message_id")};
}

DailyPart DiscussionStore::begin_part(const DailyKey& key, const std::optional<DailyPart>& previous, std::int64_t started_at) {
	const auto generation = previous ? previous->generation + 1 : 0;
	store_.write([&](org::Tx& tx) {
		return tx.exec(R"(INSERT INTO team_discussion_daily_parts (guild_id,team_id,channel_id,day,part,notice_id,generation,started_at,message_id)
      VALUES (?,?,?,?,?,?,?,?,NULL)
      ON CONFLICT (guild_id,team_id,channel_id,day,part,notice_id) DO UPDATE SET generation=excluded.generation, started_at=excluded.started_at, message_id=NULL)",
			{guild_id_, key.team_id, key.channel_id, key.day, key.part, key.notice_id, generation, started_at});
	});
	return {generation, started_at, std::nullopt};
}

void DiscussionStore::receive_part(const DailyKey& key, std::int64_t generation, const std::string& message_id) {
	const auto changed = store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE team_discussion_daily_parts SET message_id=? WHERE guild_id=? AND team_id=? AND channel_id=? AND day=? AND part=? AND notice_id=? AND generation=?",
			{message_id, guild_id_, key.team_id, key.channel_id, key.day, key.part, key.notice_id, generation});
	});
	if (changed != 1) throw std::runtime_error("Daily discussion part changed before receipt");
}

bool DiscussionStore::reserve_answer(const QuestionPost& post, std::optional<std::int64_t> waiting_since) {
	return store_.write([&](org::Tx& tx) {
		const bool reserved = tx.exec("INSERT INTO team_discussion_answer_receipts(message_id, channel_id, team_id) VALUES (?, ?, ?) ON CONFLICT(message_id) DO NOTHING",
			{post.id, post.channel_id, post.team_id}) == 1;
		if (reserved && waiting_since) {
			tx.exec("INSERT INTO team_discussion_answer_waiting(message_id, text_sha256, received_at) VALUES (?, ?, ?) ON CONFLICT(message_id) DO NOTHING",
				{post.id, lapilli::crypto::sha256_hex(post.text), *waiting_since});
		}
		return reserved;
	});
}

std::optional<WaitingAnswer> DiscussionStore::waiting_answer(const QuestionPost& post) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT received_at, audience FROM team_discussion_answer_waiting WHERE message_id=? AND text_sha256=?", {post.id, lapilli::crypto::sha256_hex(post.text)});
	});
	if (!row) return std::nullopt;
	return WaitingAnswer{row->at("received_at").get<std::int64_t>(), org::text_of(*row, "audience")};
}

void DiscussionStore::save_audience(const std::string& message_id, const std::string& audience) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE team_discussion_answer_waiting SET audience=? WHERE message_id=?", {audience, message_id}); });
}

void DiscussionStore::forget_waiting(const std::string& message_id) {
	store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM team_discussion_answer_waiting WHERE message_id=?", {message_id}); });
}

void DiscussionStore::resume_answers(std::int64_t since) {
	store_.write([&](org::Tx& tx) {
		tx.exec("DELETE FROM team_discussion_answer_receipts WHERE attempted_at IS NULL AND message_id IN (SELECT message_id FROM team_discussion_answer_waiting WHERE received_at>?)", {since});
		return tx.exec("DELETE FROM team_discussion_answer_waiting WHERE received_at<=? OR message_id IN (SELECT message_id FROM team_discussion_answer_receipts)", {since});
	});
}

std::int64_t DiscussionStore::send_delay(const std::string& channel_id, std::int64_t now) {
	const auto last = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT attempted_at FROM team_discussion_answer_receipts WHERE channel_id=? AND attempted_at>? ORDER BY attempted_at DESC LIMIT 1",
			{channel_id, now - kReplyCooldownMs});
	});
	return last ? last->at("attempted_at").get<std::int64_t>() + kReplyCooldownMs - now : 0;
}

bool DiscussionStore::begin_send(const QuestionPost& post, std::int64_t now) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec(R"(UPDATE team_discussion_answer_receipts SET attempted_at=?
    WHERE message_id=? AND attempted_at IS NULL AND NOT EXISTS (
      SELECT 1 FROM team_discussion_answer_receipts WHERE channel_id=? AND attempted_at>?))",
			{now, post.id, post.channel_id, now - kReplyCooldownMs});
	}) == 1;
}

void DiscussionStore::confirm_answer(const std::string& message_id, const std::string& reply_id) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE team_discussion_answer_receipts SET reply_id=? WHERE message_id=? AND attempted_at IS NOT NULL", {reply_id, message_id});
	});
}

std::optional<LinkRead> DiscussionStore::cached_link(const std::string& team_id, const std::string& post_id, const std::string& target) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT status, value FROM team_discussion_link_cache WHERE team_id=? AND message_id=? AND url_hash=?", {team_id, post_id, lapilli::crypto::sha256_hex(target)});
	});
	if (!row) return std::nullopt;
	return LinkRead{row->at("status") == "read", text_at(*row, "value")};
}

LinkRead DiscussionStore::save_link(const std::string& team_id, const std::string& post_id, const std::string& target, const LinkRead& value) {
	const auto inserted = store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO team_discussion_link_cache(team_id, message_id, url_hash, status, value) VALUES(?,?,?,?,?) ON CONFLICT(team_id, message_id, url_hash) DO NOTHING",
			{team_id, post_id, lapilli::crypto::sha256_hex(target), value.read ? "read" : "unverified", value.text});
	});
	return inserted > 0 ? value : cached_link(team_id, post_id, target).value_or(value);
}

std::optional<Json> DiscussionStore::recorded_post(const std::string& team_id, const std::string& message_id) {
	return store_.read([&](org::Tx& tx) {
		return tx.first("SELECT channel_id, attachments_json FROM team_discussion_messages WHERE team_id=? AND message_id=?", {team_id, message_id});
	});
}

} // namespace concordia::discussion
