import { isDbPort, queryOne } from "./port/db-port.js";
/**
 * agent_instructions (migration 150) の読み書き。 判定はしない (instruction-policy.ts が持つ)。
 * 状態の更新は「今の status がこれなら」 の条件付き UPDATE にして、 判定と書き込みの間で
 * 他の要求が先に遷移させても上書きしない。
 *
 * @implements spec/feature/agent-instructions-bridge.md — 指令キューの保存
 */

import { dialectOf } from "./port/dialect.js";
import type { DbQueryable } from "./port/types.js";
import type { FinalStatus, InstructionStatus } from "../agent-instructions/instruction-policy.js";

export interface AgentInstructionRow {
  id: string;
  agent: string;
  type: string;
  title: string;
  body: string;
  /** JSON 文字列。 */
  params: string;
  status: InstructionStatus;
  created_at: string;
  acked_at: string | null;
  finished_at: string | null;
  result_summary: string | null;
  /** JSON 文字列。 */
  result_detail: string | null;
}

export type NewAgentInstruction = Pick<AgentInstructionRow, "id" | "agent" | "type" | "title" | "body" | "params" | "created_at">;

export type RequeuedInstruction = Pick<AgentInstructionRow, "id" | "agent" | "title">;

export interface AgentInstructionStore {
  /**
   * run を 1 つの書き込みのトランザクションで行う。 run には同じトランザクションの store と口を渡す。
   * すでにトランザクションの中の store なら、 そのまま run を呼ぶ。
   */
  withTransaction<T>(run: (store: AgentInstructionStore, tx: DbQueryable) => Promise<T>): Promise<T>;
  insert(row: NewAgentInstruction): Promise<void>;
  find(id: string): Promise<AgentInstructionRow | null>;
  listByStatus(agent: string, status: InstructionStatus, limit: number): Promise<AgentInstructionRow[]>;
  /** pending → acked。 遷移できたら true。 */
  markAcked(id: string, ackedAt: string): Promise<boolean>;
  /** pending / acked → done / failed。 pending からなら acked_at も同時に入れる。 遷移できたら true。 */
  markFinished(id: string, update: { status: FinalStatus; finishedAt: string; summary: string; detail: string | null }): Promise<boolean>;
  /** 新しい順の一覧 (人が見る用)。 agent / status は省略で全部。 */
  listRecent(filter: { agent?: string | undefined; status?: InstructionStatus | undefined; limit: number }): Promise<AgentInstructionRow[]>;
  /** acked_at が cutoff より前の acked を pending に戻す。 戻した指令。 */
  requeueAckedBefore(cutoff: string, requeuedAt: string): Promise<RequeuedInstruction[]>;
  /** finished_at が cutoff より前の done / failed を消す。 消した件数。 */
  purgeFinishedBefore(cutoff: string): Promise<number>;
  /** params.dedupe_key が一致する指令 (cron 由来の二重登録防止、spec/feature/parttimer-agent-dispatch.md)。 */
  findByDedupeKey(key: string): Promise<AgentInstructionRow | null>;
  /** params.dedupe_key が prefix で始まり、 created_at が cutoff より前の pending。 古い順。 */
  listPendingWithDedupePrefixBefore(prefix: string, cutoff: string): Promise<AgentInstructionRow[]>;
  /** pending → failed (Cc が期限切れで閉じる)。 acked 以降は触らない。 遷移できたら true。 */
  markExpired(id: string, update: { finishedAt: string; summary: string; detail: string | null }): Promise<boolean>;
  /** params.job が一致する done のうち最新の要約。 */
  lastDoneSummaryForJob(job: string): Promise<string | null>;
}

export class SqliteAgentInstructionStore implements AgentInstructionStore {
  /** db は口そのもの (DbPort) か、 トランザクションの中の口 (DbTransaction)。 */
  constructor(private readonly db: DbQueryable) {}

  async withTransaction<T>(run: (store: AgentInstructionStore, tx: DbQueryable) => Promise<T>): Promise<T> {
    if (!isDbPort(this.db)) return run(this, this.db);
    return this.db.transaction((tx) => run(new SqliteAgentInstructionStore(tx), tx), { mode: "write" });
  }

  async evidence(agent: string): Promise<{ last_success_at: string | null; last_failure_at: string | null;
    last_failure_reason: string | null; pending: number; running: number }> {
    const counts = await queryOne<{ pending: number; running: number; last_success_at: string | null }>(this.db, `SELECT
      COUNT(CASE WHEN status = 'pending' THEN 1 END) AS pending,
      COUNT(CASE WHEN status = 'acked' THEN 1 END) AS running,
      MAX(CASE WHEN status = 'done' THEN finished_at END) AS last_success_at
      FROM agent_instructions WHERE agent = ?`, [agent]);
    const failed = await queryOne<{ finished_at: string; result_summary: string | null }>(this.db, `SELECT finished_at, result_summary FROM agent_instructions
      WHERE agent = ? AND status = 'failed' ORDER BY finished_at DESC, id DESC LIMIT 1`, [agent]);
    return {
      pending: counts?.pending ?? 0,
      running: counts?.running ?? 0,
      last_success_at: counts?.last_success_at ?? null,
      last_failure_at: failed?.finished_at ?? null,
      last_failure_reason: failed?.result_summary ?? null,
    };
  }

  async insert(row: NewAgentInstruction): Promise<void> {
    await this.db.exec(`
      INSERT INTO agent_instructions (id, agent, type, title, body, params, status, created_at)
      VALUES (?, ?, ?, ?, ?, ?, 'pending', ?)
    `, [row.id, row.agent, row.type, row.title, row.body, row.params, row.created_at]);
  }

  async find(id: string): Promise<AgentInstructionRow | null> {
    const row = await queryOne<AgentInstructionRow>(this.db, `SELECT * FROM agent_instructions WHERE id = ?`, [id]);
    return row ?? null;
  }

  async listByStatus(agent: string, status: InstructionStatus, limit: number): Promise<AgentInstructionRow[]> {
    return await this.db.query<AgentInstructionRow>(`
      SELECT * FROM agent_instructions
       WHERE agent = ? AND status = ?
       ORDER BY created_at ASC, id ASC
       LIMIT ?
    `, [agent, status, limit]);
  }

  async listRecent(filter: { agent?: string | undefined; status?: InstructionStatus | undefined; limit: number }): Promise<AgentInstructionRow[]> {
    const agent = filter.agent ?? null;
    const status = filter.status ?? null;
    return this.db.query<AgentInstructionRow>(`
      SELECT * FROM agent_instructions
       WHERE (CAST(? AS TEXT) IS NULL OR agent = ?) AND (CAST(? AS TEXT) IS NULL OR status = ?)
       ORDER BY created_at DESC, id DESC
       LIMIT ?
    `, [agent, agent, status, status, filter.limit]);
  }

  async markAcked(id: string, ackedAt: string): Promise<boolean> {
    const result = await this.db.exec(`
      UPDATE agent_instructions SET status = 'acked', acked_at = ?
       WHERE id = ? AND status = 'pending'
    `, [ackedAt, id]);
    return result.changes === 1;
  }

  async markFinished(id: string, update: { status: FinalStatus; finishedAt: string; summary: string; detail: string | null }): Promise<boolean> {
    const result = await this.db.exec(`
      UPDATE agent_instructions
         SET status = ?, finished_at = ?, result_summary = ?, result_detail = ?,
             acked_at = COALESCE(acked_at, ?)
       WHERE id = ? AND status IN ('pending', 'acked')
    `, [update.status, update.finishedAt, update.summary, update.detail, update.finishedAt, id]);
    return result.changes === 1;
  }

  async requeueAckedBefore(cutoff: string, requeuedAt: string): Promise<RequeuedInstruction[]> {
    return this.withTransaction(async (_store, tx) => {
      const rows = await tx.query<RequeuedInstruction>(`
      UPDATE agent_instructions SET status = 'pending', acked_at = NULL
       WHERE status = 'acked' AND acked_at < ?
       RETURNING id, agent, title
    `, [cutoff]);
      if (rows.length > 0) {
        await tx.exec(`
          INSERT INTO agent_instruction_requeue_counts (jst_date, count) VALUES (?, ?)
          ON CONFLICT(jst_date) DO UPDATE SET count = agent_instruction_requeue_counts.count + excluded.count
        `, [jstDateOf(requeuedAt), rows.length]);
      }
      return rows;
    });
  }

  async findByDedupeKey(key: string): Promise<AgentInstructionRow | null> {
    const row = await queryOne<AgentInstructionRow>(this.db, `
      SELECT * FROM agent_instructions
       WHERE ${dialectOf(this.db).jsonValid("params")} AND ${dialectOf(this.db).jsonText("params", "$.dedupe_key")} = ?
       ORDER BY created_at ASC, id ASC
       LIMIT 1
    `, [key]);
    return row ?? null;
  }

  async listPendingWithDedupePrefixBefore(prefix: string, cutoff: string): Promise<AgentInstructionRow[]> {
    return await this.db.query<AgentInstructionRow>(`
      SELECT * FROM agent_instructions
       WHERE status = 'pending' AND created_at < ?
         AND ${dialectOf(this.db).jsonValid("params")}
         AND substr(COALESCE(${dialectOf(this.db).jsonText("params", "$.dedupe_key")}, ''), 1, ?) = ?
       ORDER BY created_at ASC, id ASC
    `, [cutoff, prefix.length, prefix]);
  }

  async markExpired(id: string, update: { finishedAt: string; summary: string; detail: string | null }): Promise<boolean> {
    // acked_at は入れない (受け取られなかった事実を残す)。 acked 以降は外部エージェントが持っているので触らない。
    const result = await this.db.exec(`
      UPDATE agent_instructions
         SET status = 'failed', finished_at = ?, result_summary = ?, result_detail = ?
       WHERE id = ? AND status = 'pending'
    `, [update.finishedAt, update.summary, update.detail, id]);
    return result.changes === 1;
  }

  async lastDoneSummaryForJob(job: string): Promise<string | null> {
    const row = await queryOne<{ result_summary: string | null }>(this.db, `
      SELECT result_summary FROM agent_instructions
       WHERE status = 'done' AND ${dialectOf(this.db).jsonValid("params")} AND ${dialectOf(this.db).jsonText("params", "$.job")} = ?
       ORDER BY finished_at DESC, id DESC
       LIMIT 1
    `, [job]);
    return row?.result_summary ?? null;
  }

  async purgeFinishedBefore(cutoff: string): Promise<number> {
    const result = await this.db.exec(`
      DELETE FROM agent_instructions
       WHERE status IN ('done', 'failed') AND finished_at < ?
    `, [cutoff]);
    return Number(result.changes ?? 0);
  }
}

const JST_OFFSET_MS = 9 * 60 * 60 * 1000;

/** ISO の時刻の日本時間の日付 (`YYYY-MM-DD`。 前の SQL の `date(?, '+9 hours')` と同じ)。 */
export function jstDateOf(iso: string): string {
  const ms = Date.parse(iso);
  if (!Number.isFinite(ms)) throw new Error(`invalid timestamp: ${iso}`);
  return new Date(ms + JST_OFFSET_MS).toISOString().slice(0, 10);
}
