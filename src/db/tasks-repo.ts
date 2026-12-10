import type { DbQueryable, DbValue } from "./port/types.js";
import { inWriteTransaction, queryOne } from "./port/db-port.js";

export type PendingTaskKind =
  | "chitchat-suggest"
  | "chat-reply"
  | "review-summary"
  | "peer-log-react"
  | "stat-collect"
  | "title-suggest"
  | "pr-ci-followup"
  // 他セッションのエスカレーション開始に伴う作業停止 claim (spec/feature/escalation-mode.md)
  | "work-stop-claim";
// 廃止: "daily-report" (report 経路が独白を担う) / "session-departed"
// (離脱告知は中央 Haiku の司会発話に統合)。 2026-06 blackbox-chat 移行。

export interface PendingTaskRow {
  id: number;
  session_id: string;
  kind: PendingTaskKind;
  payload: string; // JSON
  created_at: number;
  delivered_at: number | null;
  expires_at: number;
  /** retry 回数. 0 = 初回。 上限到達で諦める. */
  retries: number;
  /** 直近の配信試行 ts (delivered_at と同じ値か、 retry で更新). */
  last_attempt_at: number | null;
  /** 大きいほど先に配信される. 既定 0. 作業停止 claim だけがキュー先頭へ割り込む. */
  priority: number;
}

/** 作業停止 claim をキュー末尾に積まないための優先度 (spec/feature/escalation-mode.md §2). */
export const STOP_CLAIM_PRIORITY = 100;

const DEFAULT_TTL_SEC = 30 * 60; // 30 分
const DEFAULT_RETRY_AFTER_SEC = 5 * 60; // 配信後 5 分応答なしで retry 対象
const DEFAULT_MAX_RETRIES = 3;

export class TasksRepo {
  constructor(private readonly db: DbQueryable) {}

  async enqueue(input: {
    session_id: string;
    kind: PendingTaskKind;
    payload: object;
    ttlSec?: number;
    /** 大きいほど先に配信される. 省略時 0 (通常キュー). */
    priority?: number;
    /** テスト用: created_at に使う epoch 秒. 省略時は Math.floor(Date.now() / 1000).
     *  expires_at は常に実 wall-clock ベースで計算するため、 模擬時刻を渡しても
     *  pull() の期限チェックには影響しない. */
    now?: number;
  }): Promise<PendingTaskRow> {
    const createdAt = input.now ?? Math.floor(Date.now() / 1000);
    const wallNow = Math.floor(Date.now() / 1000);
    const ttl = input.ttlSec ?? DEFAULT_TTL_SEC;
    return (await queryOne<PendingTaskRow>(this.db, `INSERT INTO pending_tasks(session_id, kind, payload, created_at, delivered_at, expires_at, priority)
         VALUES (?, ?, ?, ?, NULL, ?, ?) RETURNING *`, [input.session_id, input.kind, JSON.stringify(input.payload), createdAt, wallNow + ttl, input.priority ?? 0]))!;
  }

  /**
   * Pull undelivered tasks for a session and mark delivered.
   * 返却後すぐ消費される想定 (hook の出力にしか使わない).
   */
  async pull(sessionId: string, limit = 20): Promise<PendingTaskRow[]> {
    const now = Math.floor(Date.now() / 1000);
    // 読んで配信済みにするまでを 1 つの書き込みのトランザクションにする (同じ task を二重に渡さない)。
    return inWriteTransaction(this.db, async (tx) => {
      const rows = await tx.query<PendingTaskRow>(`SELECT * FROM pending_tasks
           WHERE session_id = ? AND delivered_at IS NULL AND expires_at > ?
           ORDER BY priority DESC, created_at ASC LIMIT ?`, [sessionId, now, limit]);
      if (rows.length === 0) return [];
      const ids = rows.map((r) => r.id);
      const placeholder = ids.map(() => "?").join(",");
      await tx.exec(`UPDATE pending_tasks
             SET delivered_at = ?, last_attempt_at = ?
           WHERE id IN (${placeholder})`, [now, now, ...ids]);
      return rows.map((r) => ({ ...r, delivered_at: now, last_attempt_at: now }));
    });
  }

  /**
   * 配信済みだが session が応答していない (= 同じ session の新規 prompt event が来てない or
   * 後段の chat 投稿が無い) task を retry 対象として delivered_at=NULL に戻す.
   *
   * dispatcher / sweeper から呼び出され、 「配信から retryAfterSec 秒経過、 retries < maxRetries」
   * の条件を満たす task を再送可能にする.
   *
   * 「応答有無」 の判断はここでは行わず、 呼び出し側が `markRespondedSince` で応答済 task を
   * 切り分けてから再送候補を本関数に渡す.
   */
  async requeueForRetry(opts: {
    retryAfterSec?: number;
    maxRetries?: number;
    now?: number;
    kinds?: PendingTaskKind[];
  } = {}): Promise<PendingTaskRow[]> {
    const now = opts.now ?? Math.floor(Date.now() / 1000);
    const retryAfter = opts.retryAfterSec ?? DEFAULT_RETRY_AFTER_SEC;
    const maxRetries = opts.maxRetries ?? DEFAULT_MAX_RETRIES;
    const kindFilter = opts.kinds && opts.kinds.length > 0
      ? ` AND kind IN (${opts.kinds.map(() => "?").join(",")})`
      : "";
    const args: DbValue[] = [now - retryAfter, maxRetries, now];
    if (opts.kinds) args.push(...opts.kinds);
    // 候補を読んで戻すまでを 1 つの書き込みのトランザクションにする (retries を二重に足さない)。
    return inWriteTransaction(this.db, async (tx) => {
      const candidates = await tx.query<PendingTaskRow>(`SELECT * FROM pending_tasks
           WHERE delivered_at IS NOT NULL
             AND last_attempt_at IS NOT NULL
             AND last_attempt_at < ?
             AND retries < ?
             AND expires_at > ?${kindFilter}`, args);
      if (candidates.length === 0) return [];
      const ids = candidates.map((r) => r.id);
      const placeholder = ids.map(() => "?").join(",");
      await tx.exec(`UPDATE pending_tasks
             SET delivered_at = NULL, retries = retries + 1
           WHERE id IN (${placeholder})`, ids);
      return candidates.map((r) => ({ ...r, delivered_at: null, retries: r.retries + 1 }));
    });
  }

  /**
   * 配信済 task を「応答受信扱い」 にする (= retry 対象から外す).
   * delivered_at は保持しつつ retries を MAX に上げて以降 requeue されないようにする.
   * 「session が新 prompt event を投げた」 等で応答とみなす経路から呼ぶ.
   */
  async markResponded(sessionId: string, kinds?: PendingTaskKind[], now = Math.floor(Date.now() / 1000)): Promise<number> {
    const kindFilter = kinds && kinds.length > 0
      ? ` AND kind IN (${kinds.map(() => "?").join(",")})`
      : "";
    const args: DbValue[] = [DEFAULT_MAX_RETRIES + 1, sessionId];
    if (kinds) args.push(...kinds);
    const r = await this.db.exec(`UPDATE pending_tasks
           SET retries = ?
         WHERE session_id = ? AND delivered_at IS NOT NULL${kindFilter}`, args);
    return Number(r.changes ?? 0);
  }

  /**
   * 指定 session で、 指定 kind の pending task が created_at >= sinceTs の範囲で
   * 既に存在するか (delivered/undelivered/expired 問わず).
   * idle stat-collect の「最後の指示以降に 1 回だけ」 抑止に使う.
   */
  async hasTaskSince(sessionId: string, kind: PendingTaskKind, sinceTs: number): Promise<boolean> {
    const row = await queryOne(this.db, `SELECT 1 FROM pending_tasks
         WHERE session_id = ? AND kind = ? AND created_at >= ?
         LIMIT 1`, [sessionId, kind, sinceTs]);
    return row !== null;
  }

  /**
   * 指定 session の **未配信** (delivered_at IS NULL) かつ **未期限切れ** な
   * pending task の数. session-status-card で「Concordia から待たせている
   * 依頼の件数」 を表示する用途.
   */
  async countUndeliveredForSession(sessionId: string, now?: number): Promise<number> {
    const t = now ?? Math.floor(Date.now() / 1000);
    const row = await queryOne<{ n: number }>(this.db, `SELECT COUNT(*) AS n FROM pending_tasks
         WHERE session_id = ? AND delivered_at IS NULL AND expires_at > ?`, [sessionId, t]);
    return row?.n ?? 0;
  }

  /**
   * 指定 session の指定 kind で「未配信 (delivered_at IS NULL) かつ未失効」 の
   * pending task が存在するか. stat-collect の二重 enqueue 抑止などに使う.
   */
  async hasUndelivered(sessionId: string, kind: PendingTaskKind, now = Math.floor(Date.now() / 1000)): Promise<boolean> {
    const row = await queryOne(this.db, `SELECT 1 FROM pending_tasks
         WHERE session_id = ? AND kind = ?
           AND delivered_at IS NULL AND expires_at > ?
         LIMIT 1`, [sessionId, kind, now]);
    return row !== null;
  }

  async find(id: number): Promise<PendingTaskRow | null> {
    return (
      (await queryOne<PendingTaskRow>(this.db, `SELECT * FROM pending_tasks WHERE id = ?`, [id])) ?? null
    );
  }

  /**
   * 指定 kind の task を破棄する (session を絞れる).
   *
   * エスカレーション解除で停止 claim を取り下げるための経路。 Cc が止まっていた間は
   * enqueue 自体が起きないが、 開始後に Cc が落ちて未配信のまま残った claim は
   * 復帰後の pull で遅れて配送されてしまう。 解除時にここで消すことで
   * 「終わったエスカレーションの停止 claim が後から届く」 を塞ぐ
   * (spec/feature/escalation-mode.md §2)。
   *
   * 配信済みの行も消す。 未配信だけを消すと、 配信済み claim が `requeueForRetry` で
   * `delivered_at = NULL` に戻され、 解除後に再配送されてしまう (= 終わった停止で
   * 相手をもう一度止める)。 戻り値は取り下げた未配信件数だけを数える —
   * 配信済みの分は相手が既に停止しており、 「取り下げ」 ではないため。
   */
  async discardByKind(kind: PendingTaskKind, sessionIds?: string[]): Promise<number> {
    if (sessionIds && sessionIds.length === 0) return 0;
    const sessionFilter = sessionIds
      ? ` AND session_id IN (${sessionIds.map(() => "?").join(",")})`
      : "";
    const args: DbValue[] = [kind];
    if (sessionIds) args.push(...sessionIds);
    return inWriteTransaction(this.db, async (tx) => {
      const undelivered = await queryOne<{ n: number }>(tx, `SELECT COUNT(*) AS n FROM pending_tasks
           WHERE kind = ? AND delivered_at IS NULL${sessionFilter}`, args);
      await tx.exec(`DELETE FROM pending_tasks WHERE kind = ?${sessionFilter}`, args);
      return undelivered?.n ?? 0;
    });
  }

  async purgeExpired(now = Math.floor(Date.now() / 1000)): Promise<number> {
    const r = await this.db.exec(`DELETE FROM pending_tasks WHERE expires_at < ?`, [now]);
    return Number(r.changes ?? 0);
  }
}
