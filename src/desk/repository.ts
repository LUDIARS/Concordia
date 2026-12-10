/**
 * desk_requests の保存 (adapter)。遷移は revision の CAS で行い、負けたら null を返す。
 *
 * 口 (DbPort) か、 呼ぶ側が開いた書き込みのトランザクションの口を受け取る (spec/design/db-port.md §8)。
 * `transaction` は、 口なら書き込みのトランザクションを開き、 トランザクションの口ならその中で行う。
 *
 * @implements spec/feature/request-desk.md — 状態の所有者 desk_requests
 */
import { dialectOf } from "../db/port/dialect.js";
import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import { inWriteTransaction } from "../db/port/write-transaction.js";
import { GEN5_PREFIX, GEN5_STAGES } from "./gen5-stage.js";
import { canTransition, type DeskRequest, type DeskState } from "./desk-request-policy.js";

export type DeskRequestPatch = Partial<Pick<DeskRequest, "state" | "spawn_id" | "session_id" | "launch_deadline_at" | "error"
  | "project_code" | "routing_repo" | "task_reference" | "previous_session_id" | "delivery" | "delivery_at" | "routing_issue" | "retry_at">>;

export type NewDeskRequest = Pick<DeskRequest, "id" | "request_key" | "origin" | "requester" | "provider" | "body"
  | "routing_enabled" | "requested_project">;

export class DeskRepository {
  constructor(private readonly db: DbQueryable) {}

  /** 発言履歴を正本にし、別セッション・利用者の引用・未知の工程は採用しない。 */
  async gen5Stage(sessionId: string): Promise<{ label: string; messageId: number } | null> {
    const labels = GEN5_STAGES.map(stage => GEN5_PREFIX + stage);
    const placeholders = labels.map(() => "?").join(",");
    const d = dialectOf(this.db);
    const lf = d.charOf(10);
    // 列の別名は WHERE で使えない (Postgres) ので、 1 行目を副問い合わせで作ってから絞る。
    const row = await queryOne<{ id: number; first_line: string }>(this.db, `
      SELECT id, first_line FROM (
        SELECT id, rtrim(substr(content, 1, ${d.position(`content || ${lf}`, lf)} - 1), ${d.charOf(13)}) AS first_line
        FROM session_messages WHERE session_id = ? AND author_type IN ('assistant','summary')
          AND content LIKE 'Gen5工程: %'
      ) AS m WHERE first_line IN (${placeholders})
      ORDER BY id DESC LIMIT 1`, [sessionId, ...labels]);
    return row ? { label: row.first_line.slice(GEN5_PREFIX.length), messageId: row.id } : null;
  }

  /**
   * run を 1 つの書き込みのトランザクションで行う。 run にはそのトランザクションの上の repo を渡す。
   * run の中では渡された repo (と tx) だけを使い、 DB 以外を待たない。
   */
  transaction<T>(run: (repo: DeskRepository, tx: DbQueryable) => Promise<T>): Promise<T> {
    return inWriteTransaction(this.db, (tx) => run(new DeskRepository(tx), tx));
  }

  /** 呼ぶ側が開いたトランザクションの上の repo。 */
  on(tx: DbQueryable): DeskRepository {
    return new DeskRepository(tx);
  }

  find(id: string): Promise<DeskRequest | null> {
    return queryOne<DeskRequest>(this.db, "SELECT * FROM desk_requests WHERE id = ?", [id]);
  }

  findByKey(key: string): Promise<DeskRequest | null> {
    return queryOne<DeskRequest>(this.db, "SELECT * FROM desk_requests WHERE request_key = ?", [key]);
  }

  findBySession(sessionId: string): Promise<DeskRequest | null> {
    return queryOne<DeskRequest>(this.db, `SELECT * FROM desk_requests WHERE session_id = ?
      ORDER BY (state = 'running' AND (routing_enabled = 0 OR delivery = 'claimed')) DESC, delivery_at DESC, created_at DESC LIMIT 1`,
    [sessionId]);
  }

  /** 新しい順。 */
  list(limit: number): Promise<DeskRequest[]> {
    return this.db.query<DeskRequest>("SELECT * FROM desk_requests ORDER BY created_at DESC, id DESC LIMIT ?", [limit]);
  }

  /** 古い順 (先に受けたものから起動する)。 */
  async listByStates(states: readonly DeskState[], limit: number): Promise<DeskRequest[]> {
    if (!states.length) return [];
    const marks = states.map(() => "?").join(",");
    return this.db.query<DeskRequest>(
      `SELECT * FROM desk_requests WHERE routing_enabled = 0 AND state IN (${marks}) ORDER BY created_at ASC, id ASC LIMIT ?`,
      [...states, limit],
    );
  }

  dueForRouting(now: number): Promise<DeskRequest | null> {
    return queryOne<DeskRequest>(this.db, `SELECT * FROM desk_requests WHERE routing_enabled = 1
      AND (routing_issue IS NULL OR (routing_issue = 'delivery' AND delivery IN ('sending', 'sent', 'claimed')))
      AND state IN ('accepted', 'launching', 'launch_unknown', 'running') AND retry_at <= ?
      ORDER BY retry_at, created_at, id LIMIT 1`, [now]);
  }

  async pendingLaunches(projectCode: string): Promise<{ forProject: boolean; total: number }> {
    const row = await queryOne<{ total: number; project: number | null }>(this.db, `SELECT COUNT(*) AS total,
        COUNT(CASE WHEN project_code = ? THEN 1 END) AS project
      FROM desk_requests WHERE routing_enabled = 1 AND state IN ('launching', 'launch_unknown')`, [projectCode]);
    return { forProject: Number(row?.project ?? 0) > 0, total: Number(row?.total ?? 0) };
  }

  projectLaunch(projectCode: string): Promise<DeskRequest | null> {
    return queryOne<DeskRequest>(this.db, `SELECT * FROM desk_requests WHERE routing_enabled = 1 AND project_code = ?
      AND spawn_id IS NOT NULL AND launch_deadline_at IS NOT NULL
      ORDER BY launch_deadline_at DESC, id DESC LIMIT 1`, [projectCode]);
  }

  offeredRequests(projectCode: string): Promise<DeskRequest[]> {
    return this.db.query<DeskRequest>(`SELECT * FROM desk_requests WHERE routing_enabled = 1 AND project_code = ?
      AND state IN ('accepted', 'running', 'launching', 'launch_unknown')
      AND (delivery IN ('sending', 'sent', 'claimed') OR previous_session_id IS NOT NULL)`, [projectCode]);
  }

  async hasOutstandingDelivery(sessionId: string): Promise<boolean> {
    return (await queryOne(this.db, `SELECT 1 AS found FROM desk_requests WHERE routing_enabled = 1 AND session_id = ?
      AND state = 'running' AND delivery IN ('sending', 'sent') LIMIT 1`, [sessionId])) !== null;
  }

  async latestDelivery(sessionId: string): Promise<number> {
    const row = await queryOne<{ latest: number | null }>(this.db,
      "SELECT MAX(delivery_at) AS latest FROM desk_requests WHERE session_id = ?", [sessionId]);
    return Number(row?.latest ?? 0);
  }

  routingIssues(): Promise<DeskRequest[]> {
    return this.db.query<DeskRequest>("SELECT * FROM desk_requests WHERE routing_issue IS NOT NULL ORDER BY created_at");
  }

  insert(input: NewDeskRequest, now: number): Promise<DeskRequest> {
    return inWriteTransaction(this.db, async (tx) => {
      await tx.exec(`INSERT INTO desk_requests (id, request_key, origin, requester, provider, body, state, created_at, updated_at,
          revision, routing_enabled, requested_project)
        VALUES (?, ?, ?, ?, ?, ?, 'accepted', ?, ?, 1, ?, ?)`, [
        input.id, input.request_key, input.origin, input.requester, input.provider, input.body, now, now,
        input.routing_enabled ?? 0, input.requested_project ?? null,
      ]);
      return (await queryOne<DeskRequest>(tx, "SELECT * FROM desk_requests WHERE id = ?", [input.id]))!;
    });
  }

  /** 状態の遷移。許されない遷移・他者が先に進めた (revision 違い) なら null。 */
  async transition(current: DeskRequest, patch: DeskRequestPatch, now: number): Promise<DeskRequest | null> {
    if (patch.state && patch.state !== current.state && !canTransition(current.state, patch.state)) return null;
    const next = { ...current, ...patch };
    return inWriteTransaction(this.db, async (tx) => {
      const { changes } = await tx.exec(`UPDATE desk_requests SET state = ?, spawn_id = ?, session_id = ?,
          launch_deadline_at = ?, error = ?, updated_at = ?, revision = revision + 1,
          project_code = ?, routing_repo = ?, task_reference = ?,
          previous_session_id = ?, delivery = ?, delivery_at = ?,
          routing_issue = ?, retry_at = ?
        WHERE id = ? AND revision = ?`, [
        next.state, next.spawn_id, next.session_id,
        next.launch_deadline_at, next.error, now,
        next.project_code ?? null, next.routing_repo ?? null, next.task_reference ?? null,
        next.previous_session_id ?? null, next.delivery ?? null, next.delivery_at ?? null,
        next.routing_issue ?? null, next.retry_at ?? 0,
        current.id, current.revision,
      ]);
      return changes === 1 ? queryOne<DeskRequest>(tx, "SELECT * FROM desk_requests WHERE id = ?", [current.id]) : null;
    });
  }

  /** Discord の依頼スレッドを覚える。既に別のスレッドがあれば変えない。 */
  async attachThread(id: string, threadId: string): Promise<boolean> {
    const { changes } = await this.db.exec(
      "UPDATE desk_requests SET discord_thread_id = ? WHERE id = ? AND (discord_thread_id IS NULL OR discord_thread_id = ?)",
      [threadId, id, threadId],
    );
    return changes === 1;
  }
}
