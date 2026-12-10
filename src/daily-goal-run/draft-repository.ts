/**
 * デイリーゴールの下書き (投稿から読み取ったが登録に足りないもの) の永続化。
 *
 * @implements spec/feature/daily-goal-run.md — 2. 下書きと聞き返し / CC-DG-INV-02
 *
 * 1 投稿 (source_message_id) に下書き 1 行。 登録したら registered にし、 同じ投稿から
 * 2 件目のゴールを作らない。 締切を過ぎた open の下書きは expired にする。
 */

import { execStatements, lazySchema } from "../db/port/lazy-schema.js";
import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import type { DailyGoalDraft, DraftStatus, ExtractedGoal, PostField } from "./domain.js";

interface DraftRow {
  id: string; business_date: string; source_message_id: string; author_user_id: string; guild_id: string; channel_id: string;
  thread_id: string | null; text_parts: string; extracted: string | null; missing: string; status: DraftStatus; goal_id: string | null;
  created_at: number; updated_at: number;
}

async function ensureDraftTable(db: DbQueryable): Promise<void> {
  await execStatements(db, [
    `CREATE TABLE IF NOT EXISTS daily_goal_drafts (
      id TEXT PRIMARY KEY, business_date TEXT NOT NULL, source_message_id TEXT NOT NULL UNIQUE, author_user_id TEXT NOT NULL,
      guild_id TEXT NOT NULL, channel_id TEXT NOT NULL, thread_id TEXT, text_parts TEXT NOT NULL, extracted TEXT,
      missing TEXT NOT NULL DEFAULT '[]', status TEXT NOT NULL DEFAULT 'open', goal_id TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
    )`,
    `CREATE INDEX IF NOT EXISTS daily_goal_drafts_date ON daily_goal_drafts(business_date, status)`,
    `CREATE INDEX IF NOT EXISTS daily_goal_drafts_thread ON daily_goal_drafts(thread_id)`
  ]);
}

export class DailyGoalDraftRepository {
  private readonly schema: () => Promise<void>;

  constructor(private readonly db: DbQueryable) {
    this.schema = lazySchema(db, ensureDraftTable);
  }

  private decode(raw: unknown): DailyGoalDraft | null {
    if (!raw) return null;
    const r = raw as DraftRow;
    return {
      id: r.id, businessDate: r.business_date, sourceMessageId: r.source_message_id, authorUserId: r.author_user_id,
      guildId: r.guild_id, channelId: r.channel_id, textParts: JSON.parse(r.text_parts) as string[],
      extracted: r.extracted ? JSON.parse(r.extracted) as ExtractedGoal : null, missing: JSON.parse(r.missing) as PostField[],
      status: r.status, createdAt: r.created_at, updatedAt: r.updated_at,
      ...(r.thread_id ? { threadId: r.thread_id } : {}),
      ...(r.goal_id ? { goalId: r.goal_id } : {}),
    };
  }

  /** 投稿 1 件の下書きを作る。 同じ投稿の再配送は既存行を返す。 */
  async create(input: Pick<DailyGoalDraft, "id" | "businessDate" | "sourceMessageId" | "authorUserId" | "guildId" | "channelId" | "textParts"> & { now: number }): Promise<{ draft: DailyGoalDraft; created: boolean }> {
    await this.schema();
    const info = await this.db.exec(`INSERT INTO daily_goal_drafts (id,business_date,source_message_id,author_user_id,guild_id,channel_id,text_parts,created_at,updated_at)
      VALUES (?,?,?,?,?,?,?,?,?) ON CONFLICT DO NOTHING`, [input.id, input.businessDate, input.sourceMessageId, input.authorUserId, input.guildId, input.channelId,
      JSON.stringify(input.textParts), input.now, input.now
    ]);
    return { draft: (await this.bySourceMessage(input.sourceMessageId))!, created: info.changes === 1 };
  }

  async byId(id: string): Promise<DailyGoalDraft | null> { await this.schema(); return this.decode(await queryOne(this.db, "SELECT * FROM daily_goal_drafts WHERE id=?", [id])); }
  async bySourceMessage(messageId: string): Promise<DailyGoalDraft | null> {
    await this.schema();
    return this.decode(await queryOne(this.db, "SELECT * FROM daily_goal_drafts WHERE source_message_id=?", [messageId]));
  }
  async byThread(threadId: string): Promise<DailyGoalDraft | null> {
    await this.schema();
    return this.decode(await queryOne(this.db, "SELECT * FROM daily_goal_drafts WHERE thread_id=? ORDER BY created_at DESC LIMIT 1", [threadId]));
  }
  /** 業務日の下書き。 status を省くと全状態。 */
  async onDate(businessDate: string, statuses?: readonly DraftStatus[]): Promise<DailyGoalDraft[]> {
    await this.schema();
    const where = statuses?.length ? ` AND status IN (${statuses.map(() => "?").join(",")})` : "";
    return (await this.db.query(`SELECT * FROM daily_goal_drafts WHERE business_date=?${where} ORDER BY created_at`, [businessDate, ...(statuses ?? [])])).map((r) => this.decode(r)!);
  }
  async openDates(): Promise<string[]> {
    await this.schema();
    return (await this.db.query<{ business_date: string }>("SELECT DISTINCT business_date FROM daily_goal_drafts WHERE status='open'"))
      .map((r) => r.business_date);
  }

  /** 読み直しの結果を保存する。 open の下書きだけ。 */
  async saveReading(id: string, input: { textParts: string[]; extracted: ExtractedGoal | null; missing: PostField[]; now: number }): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("UPDATE daily_goal_drafts SET text_parts=?, extracted=?, missing=?, updated_at=? WHERE id=? AND status='open'", [JSON.stringify(input.textParts), input.extracted ? JSON.stringify(input.extracted) : null, JSON.stringify(input.missing), input.now, id])).changes === 1;
  }
  async setThread(id: string, threadId: string, now: number): Promise<void> {
    await this.schema();
    await this.db.exec("UPDATE daily_goal_drafts SET thread_id=COALESCE(thread_id, ?), updated_at=? WHERE id=?", [threadId, now, id]);
  }
  /** 登録の CAS。 open の下書きだけが 1 回だけ registered になる。 */
  async markRegistered(id: string, goalId: string, now: number): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("UPDATE daily_goal_drafts SET status='registered', goal_id=?, updated_at=? WHERE id=? AND status='open'", [goalId, now, id])).changes === 1;
  }
  /** 締切を迎えた open の下書きを expired にする。 */
  async expireOn(businessDate: string, now: number): Promise<number> {
    await this.schema();
    return (await this.db.exec("UPDATE daily_goal_drafts SET status='expired', updated_at=? WHERE business_date=? AND status='open'", [now, businessDate])).changes;
  }
}
