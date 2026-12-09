/**
 * escalation_events — エスカレーションモードの監査記録 (spec/feature/escalation-mode.md §1).
 *
 * `sessions.escalation_mode` が「今そうであるか」だけを持つのに対し、 こちらは
 * 「誰がいつ何のために規律を外し、 いつ戻したか」 を期間として残す。 モードは記録であって
 * 権限昇格ではない、 という設計の実体がこのテーブル。
 *
 * 状態列 (sessions) と監査行 (escalation_events) は 1 トランザクションで動かす。
 * 片方だけ進むと「エスカレーション中だが理由が読めない」 行が残り、 後追いレビューが成立しない。
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。
 */

import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";

/** 宣言の出所。 `api` = Cc 稼働中の HTTP 宣言、 `transcript` = Cc 停止中の transcript record。 */
export type EscalationSource = "api" | "transcript";

export interface EscalationEventRow {
  id: number;
  session_id: string;
  actor: string;
  reason: string;
  started_at: number;
  ended_at: number | null;
  note: string | null;
  source: EscalationSource;
}

export interface StartEscalationInput {
  session_id: string;
  actor: string;
  reason: string;
  started_at?: number;
  source?: EscalationSource;
}

export interface EndEscalationInput {
  session_id: string;
  note?: string | null;
  ended_at?: number;
}

export class EscalationRepo {
  constructor(private readonly db: DbQueryable) {}

  /**
   * エスカレーションを開始し、 開いたままの event 行を返す。
   * 既に開始済みなら既存の open event をそのまま返す (二重 start を新しい期間にしない)。
   */
  start(input: StartEscalationInput): Promise<EscalationEventRow> {
    const startedAt = input.started_at ?? Math.floor(Date.now() / 1000);
    const source = input.source ?? "api";
    return inWriteTransaction(this.db, async (tx): Promise<EscalationEventRow> => {
      const repo = new EscalationRepo(tx);
      const open = await repo.findOpen(input.session_id);
      if (open) return open;
      const inserted = await queryOne<{ id: number }>(
        tx,
        `INSERT INTO escalation_events(session_id, actor, reason, started_at, ended_at, note, source)
         VALUES (?, ?, ?, ?, NULL, NULL, ?)
         RETURNING id`,
        [input.session_id, input.actor, input.reason, startedAt, source],
      );
      await tx.exec(`UPDATE sessions SET escalation_mode = 1 WHERE id = ?`, [input.session_id]);
      return (await repo.find(Number(inserted!.id)))!;
    });
  }

  /**
   * エスカレーションを解除する。 開いている event が無ければ null を返し、
   * `sessions.escalation_mode` だけは 0 に戻す (状態と記録の食い違いを残さない)。
   */
  end(input: EndEscalationInput): Promise<EscalationEventRow | null> {
    const endedAt = input.ended_at ?? Math.floor(Date.now() / 1000);
    return inWriteTransaction(this.db, async (tx): Promise<EscalationEventRow | null> => {
      const repo = new EscalationRepo(tx);
      const open = await repo.findOpen(input.session_id);
      await tx.exec(`UPDATE sessions SET escalation_mode = 0 WHERE id = ?`, [input.session_id]);
      if (!open) return null;
      await tx.exec(`UPDATE escalation_events SET ended_at = ?, note = ? WHERE id = ?`, [endedAt, input.note ?? null, open.id]);
      return (await repo.find(open.id))!;
    });
  }

  find(id: number): Promise<EscalationEventRow | null> {
    return queryOne<EscalationEventRow>(this.db, `SELECT * FROM escalation_events WHERE id = ?`, [id]);
  }

  /** その session で開いたままの (= 解除されていない) event。 */
  findOpen(sessionId: string): Promise<EscalationEventRow | null> {
    return queryOne<EscalationEventRow>(
      this.db,
      `SELECT * FROM escalation_events
       WHERE session_id = ? AND ended_at IS NULL
       ORDER BY started_at DESC, id DESC LIMIT 1`,
      [sessionId],
    );
  }

  /** エスカレーション中の session id 一覧 (停止 claim の除外対象)。 */
  async listEscalatedSessionIds(): Promise<string[]> {
    const rows = await this.db.query<{ id: string }>(`SELECT id FROM sessions WHERE escalation_mode = 1`);
    return rows.map((row) => row.id);
  }

  async isEscalated(sessionId: string): Promise<boolean> {
    const row = await queryOne<{ escalation_mode: number }>(
      this.db, `SELECT escalation_mode FROM sessions WHERE id = ?`, [sessionId],
    );
    return (row?.escalation_mode ?? 0) === 1;
  }

  listBySession(sessionId: string, limit = 20): Promise<EscalationEventRow[]> {
    return this.db.query<EscalationEventRow>(
      `SELECT * FROM escalation_events
       WHERE session_id = ?
       ORDER BY started_at DESC, id DESC LIMIT ?`,
      [sessionId, limit],
    );
  }

  /**
   * transcript 由来の宣言を取り込む際の重複判定。 同じ session / 同じ開始時刻の
   * event が既にあるなら作らない — tick は同じ transcript を何度も読むため。
   */
  async hasEventStartedAt(sessionId: string, startedAt: number): Promise<boolean> {
    const row = await queryOne(
      this.db, `SELECT 1 FROM escalation_events WHERE session_id = ? AND started_at = ? LIMIT 1`, [sessionId, startedAt],
    );
    return row !== null;
  }
}
