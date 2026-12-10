// @spec チーム相談のファシリテーション
import { queryOne } from "../db/port/db-port.js";
import { argsOf } from "../db/port/named-args.js";
import type { DbQueryable } from "../db/port/types.js";
import type { DiscussionDecision, DiscussionReceipt } from "./policy.js";
import type { DiscussionPost } from "./evidence-policy.js";
import { discussionDay, type DiscussionDay } from "./daily-window.js";

export interface DiscussionScope {
  teamId: string;
  channelId: string;
  surfaceId: string;
}

export interface DiscussionCandidate extends DiscussionScope {
  latestId: string;
  lastPostAt: number;
  currentSummary: string;
  evaluatedThrough: string;
  previousAttempt: string | null;
  state: "ready" | "pending";
  delta: string | null;
  proposedSummary: string | null;
  receiptIds: string;
  day: DiscussionDay;
}

type Checkpoint = { through: string; summary: string };
type CandidateRow = Omit<DiscussionCandidate, "day"> & { attemptAt: number | null; nextAfter: string };

export class DiscussionFacilitationRepository {
  constructor(private readonly db: DbQueryable, private readonly guildId: string, private readonly subsidiaryId: string | null) {}

  async candidates(): Promise<DiscussionCandidate[]> {
    const rows = await this.db.query<CandidateRow>(`
      WITH posts AS (
        SELECT m.guild_id, m.team_id, m.channel_id, m.surface_id, m.message_id, m.created_at, row_number() OVER (
          PARTITION BY m.team_id, m.channel_id ORDER BY length(m.message_id) DESC, m.message_id DESC
        ) AS rank
        FROM team_discussion_messages m
        JOIN teams t ON t.id = m.team_id
        JOIN team_surfaces s ON s.team_id = m.team_id AND s.channel_id = m.surface_id
        WHERE m.guild_id = ? AND t.subsidiary_id IS NOT DISTINCT FROM ? AND m.created_at IS NOT NULL
      )
      SELECT p.team_id AS "teamId", p.channel_id AS "channelId", p.surface_id AS "surfaceId",
        CASE WHEN f.state = 'ready' THEN f.attempt_through ELSE p.message_id END AS "latestId",
        p.created_at AS "lastPostAt", coalesce(f.current_summary, '') AS "currentSummary",
        coalesce(f.evaluated_through, '') AS "evaluatedThrough", f.attempt_through AS "previousAttempt",
        CASE WHEN f.state = 'ready' THEN 'ready' ELSE 'pending' END AS state,
        f.delta, f.proposed_summary AS "proposedSummary", coalesce(f.receipt_ids, '[]') AS "receiptIds",
        CASE WHEN f.state = 'failed' THEN f.attempt_through ELSE coalesce(f.evaluated_through, '') END AS "nextAfter",
        (SELECT m.created_at FROM team_discussion_messages m
          WHERE m.team_id=p.team_id AND m.guild_id=p.guild_id AND m.channel_id=p.channel_id
            AND m.message_id=f.attempt_through) AS "attemptAt"
      FROM posts p
      LEFT JOIN team_discussion_facilitation f USING (guild_id, team_id, channel_id)
      WHERE p.rank = 1 AND (f.surface_id IS NULL OR f.surface_id = p.surface_id)
        AND (f.state IS NULL OR f.state = 'ready'
          OR (f.state IN ('done', 'failed') AND (length(p.message_id), p.message_id) >
              (length(f.attempt_through), f.attempt_through)))
      ORDER BY CASE WHEN f.state = 'ready' THEN 1 ELSE 0 END DESC, p.created_at, p.message_id
    `, [this.guildId, this.subsidiaryId]);
    const candidates: DiscussionCandidate[] = [];
    for (const row of rows) {
      if (row.state === "ready") { candidates.push({ ...row, day: discussionDay(row.attemptAt ?? row.lastPostAt) }); continue; }
      const scope = { ...row, guild: this.guildId };
      const first = (await queryOne(this.db, `
        SELECT created_at AS "postedAt" FROM team_discussion_messages
        WHERE guild_id=? AND team_id=? AND channel_id=? AND surface_id=?
          AND created_at IS NOT NULL AND (length(message_id), message_id) > (length(?), ?)
        ORDER BY length(message_id), message_id LIMIT 1
      `, argsOf(scope, "guild", "teamId", "channelId", "surfaceId", "nextAfter", "nextAfter"))) as { postedAt: number } | undefined;
      if (!first) continue;
      const day = discussionDay(first.postedAt);
      const last = (await queryOne(this.db, `
        SELECT message_id AS id FROM team_discussion_messages
        WHERE guild_id=? AND team_id=? AND channel_id=? AND surface_id=?
          AND created_at >= ? AND created_at < ?
        ORDER BY length(message_id) DESC, message_id DESC LIMIT 1
      `, argsOf({ ...scope, ...day }, "guild", "teamId", "channelId", "surfaceId", "start", "end"))) as { id: string };
      candidates.push({ ...row, latestId: last.id, day });
    }
    return candidates;
  }

  async claim(job: DiscussionCandidate): Promise<boolean> {
    return (await this.db.exec(`
      INSERT INTO team_discussion_facilitation(guild_id, team_id, channel_id, surface_id, attempt_through, state)
      SELECT ?, ?, ?, ?, ?, 'running'
      WHERE NOT EXISTS (
        SELECT 1 FROM team_discussion_messages
        WHERE guild_id=? AND team_id=? AND channel_id=? AND surface_id=?
          AND created_at >= ? AND created_at < ?
          AND (length(message_id), message_id) > (length(?), ?))
      ON CONFLICT(guild_id, team_id, channel_id) DO UPDATE SET state='running',
        attempt_through=excluded.attempt_through, delta=NULL, proposed_summary=NULL, receipt_ids='[]'
      WHERE team_discussion_facilitation.state IN ('done', 'failed')
        AND team_discussion_facilitation.attempt_through IS NOT DISTINCT FROM ?
    `, argsOf(this.key(job), "guild", "teamId", "channelId", "surfaceId", "latestId", "guild", "teamId", "channelId", "surfaceId", "start", "end", "latestId", "latestId", "previousAttempt"))).changes === 1;
  }

  async posts(job: DiscussionCandidate): Promise<DiscussionPost[]> {
    return (await this.db.query(`
      SELECT message_id AS id, content, attachments_json AS "attachmentsJson" FROM team_discussion_messages
      WHERE guild_id=? AND team_id=? AND channel_id=? AND surface_id=?
        AND created_at >= ? AND created_at < ?
        AND (length(message_id), message_id) > (length(?), ?)
        AND (length(message_id), message_id) <= (length(?), ?)
      ORDER BY length(message_id), message_id
    `, argsOf(this.key(job), "guild", "teamId", "channelId", "surfaceId", "start", "end", "evaluatedThrough", "evaluatedThrough", "latestId", "latestId"))) as DiscussionPost[];
  }

  async saveDecision(job: DiscussionCandidate, decision: DiscussionDecision | null): Promise<void> {
    const state = !decision ? "failed" : decision.has_diff ? "ready" : "done";
    await this.db.exec(`
      UPDATE team_discussion_facilitation SET state=?, delta=?, proposed_summary=?,
        evaluated_through=CASE WHEN ?='done' THEN ? ELSE evaluated_through END
      WHERE guild_id=? AND team_id=? AND channel_id=? AND attempt_through=? AND state='running'
    `, argsOf({ ...this.key(job), state, delta: decision?.has_diff ? decision.summary : null,
      proposed: decision?.has_diff ? decision.current_summary : null }, "state", "delta", "proposed", "state", "latestId", "guild", "teamId", "channelId", "latestId"));
  }

  async claimDelivery(job: DiscussionCandidate): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE team_discussion_facilitation SET state='sending'
      WHERE guild_id=? AND team_id=? AND channel_id=? AND attempt_through=?
        AND state='ready' AND receipt_ids=?
    `, argsOf(this.key(job), "guild", "teamId", "channelId", "latestId", "receiptIds"))).changes === 1;
  }

  async saveDelivery(job: DiscussionCandidate, receipt: DiscussionReceipt | null, checkpoint: Checkpoint | null,
    state: "ready" | "done" | "failed" | "unknown"): Promise<void> {
    const ids = JSON.parse(job.receiptIds) as string[];
    if (receipt) ids.push(receipt.id);
    await this.db.exec(`
      UPDATE team_discussion_facilitation SET state=?, receipt_ids=?,
        current_summary=coalesce(?,current_summary),
        delivered_through=coalesce(?,delivered_through),
        evaluated_through=coalesce(?,evaluated_through)
      WHERE guild_id=? AND team_id=? AND channel_id=? AND attempt_through=? AND state='sending'
    `, argsOf({ ...this.key(job), state, ids: JSON.stringify(ids), summary: checkpoint?.summary ?? null,
      through: checkpoint?.through ?? null }, "state", "ids", "summary", "through", "through", "guild", "teamId", "channelId", "latestId"));
  }

  async recover(): Promise<void> {
    await this.db.exec(`
      UPDATE team_discussion_facilitation AS f SET state=CASE
        WHEN state='running' THEN 'failed'
        WHEN EXISTS (SELECT 1 FROM team_discussion_daily_ranges d WHERE d.guild_id=f.guild_id
          AND d.team_id=f.team_id AND d.channel_id=f.channel_id AND d.through_id=f.attempt_through) THEN 'ready'
        ELSE 'unknown' END
      WHERE guild_id=? AND state IN ('running','sending')
        AND EXISTS (SELECT 1 FROM teams t WHERE t.id=team_id AND t.subsidiary_id IS NOT DISTINCT FROM ?)
    `, [this.guildId, this.subsidiaryId]);
  }

  async hasDailyRange(job: DiscussionCandidate): Promise<boolean> {
    return Boolean((await queryOne(this.db, `
      SELECT 1 FROM team_discussion_daily_ranges
      WHERE guild_id=? AND team_id=? AND channel_id=? AND day=? AND through_id=?
    `, argsOf(this.key(job), "guild", "teamId", "channelId", "date", "latestId"))));
  }

  private key(job: DiscussionCandidate) {
    return { ...job, ...job.day, guild: this.guildId };
  }
}
