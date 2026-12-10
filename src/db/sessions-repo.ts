// @spec ハーネス信頼性の実装境界
/**
 * sessions / session_events / session_reports の DB アクセス層.
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。 口 (DbPort) を渡せば、 書き込みのまとまりは
 * 自分で書き込みのトランザクションを開く。 呼ぶ側のトランザクションの口 (DbTransaction) を渡せば、
 * その中で行う。
 */

import { endDiscordSessionChannelsOn } from "./discord-repo.js";
import { clampListLimit, clampListOffset } from "./list-limit.js";
import {
  delegationCallNameExpr, delegationRunIdExpr, listDelegationSessionsForRuns, type DelegationRunLinkTarget,
} from "./delegation-session-links-query.js";
import { dialectOf } from "./port/dialect.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable, DbValue } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";
import type {
  ProviderName,
  SessionEventRow,
  SessionReportRow,
  SessionRow,
  SessionStatus,
} from "../shared/types.js";

export interface MachineSummaryRow {
  host: string;
  active: number;
  lost: number;
  ended: number;
  abandoned: number;
  last_seen_at: number;
}

/**
 * heartbeat の DB への書き込みを間引く口 (KVS の presence。 src/kvs/session-presence.ts)。 presence を記録し、
 * DB の last_seen_at も書くべきかを返す。 無ければ毎回書く (今までどおり)。
 */
export interface HeartbeatGate {
  beat(sessionId: string, tsSec: number): Promise<boolean>;
}

export class SessionsRepo {
  constructor(private readonly db: DbQueryable, private readonly heartbeatGate: HeartbeatGate | null = null) {}

  /**
   * 読んで確かめてから書くまでを、 1 つの書き込みのトランザクションで行う (確かめた後に別の書き込みが
   * 挟まらない)。 run の中ではこの repo ではなく渡された repo を使い、 DB 以外のもの (通知・ネットワーク・
   * タイマー) を待たない。 通知は戻り値を見てトランザクションの後に出す (spec/design/db-port.md §3)。
   */
  transaction<T>(run: (repo: SessionsRepo) => Promise<T>): Promise<T> {
    return inWriteTransaction(this.db, (tx) => run(new SessionsRepo(tx)));
  }

  /** Commit an inspected binding and its evidence together; never overwrite a newer declaration. */
  commitImplementationBinding(input: {
    expected: Pick<SessionRow, "id" | "status" | "repo_path" | "repo_origin" | "branch" | "current_task" | "target_project">;
    patch: { current_task: string; branch: string; repo_path: string; repo_origin: string | null;
      target_project: string; active_repos: string[] };
    metadata: Record<string, unknown>;
    event: { ts: number; payload: Record<string, unknown> };
  }): Promise<boolean> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new SessionsRepo(tx);
      const current = await repo.findSession(input.expected.id);
      if (!current || current.status !== "active" || input.expected.status !== "active"
        || current.repo_path !== input.expected.repo_path || current.repo_origin !== input.expected.repo_origin
        || current.branch !== input.expected.branch || current.current_task !== input.expected.current_task
        || current.target_project !== input.expected.target_project) return false;
      await repo.patchSession(current.id, input.patch);
      await repo.mergeMetadata(current.id, input.metadata);
      await repo.appendEvent({ session_id: current.id, kind: "implementation.tool.bind", ...input.event });
      return true;
    });
  }

  /** Move a finished checkout registration home; a registration changed meanwhile is left alone. */
  restoreCheckoutRegistration(input: {
    id: string;
    expected: { repo_path: string; branch: string | null };
    next: { repo_path: string; branch: string };
    ts: number;
  }): Promise<boolean> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new SessionsRepo(tx);
      const current = await repo.findSession(input.id);
      if (!current || current.status !== "active" || current.repo_path !== input.expected.repo_path
        || current.branch !== input.expected.branch) return false;
      await repo.patchSession(current.id, { repo_path: input.next.repo_path, branch: input.next.branch });
      await repo.appendEvent({ session_id: current.id, ts: input.ts, kind: "harness.task_branch.restored",
        payload: { from: input.expected, to: input.next } });
      return true;
    });
  }

  // ─── sessions ───────────────────────────────────────

  async insertSession(input: {
    id: string;
    provider: ProviderName;
    repo_path: string;
    repo_origin: string | null;
    branch: string | null;
    host: string;
    started_at: number;
    last_seen_at: number;
    transcript_path: string | null;
    metadata: string | null;
    target_project?: string | null;
    active_repos?: string[];
    team_id?: string | null;
    department_id?: string | null;
  }): Promise<void> {
    await this.db.exec(
      `INSERT INTO sessions(
        id, provider, repo_path, repo_origin, branch, host,
        started_at, ended_at, status, last_seen_at, current_task,
        transcript_path, metadata, target_project, active_repos, team_id, department_id
      ) VALUES (?, ?, ?, ?, ?, ?, ?, NULL, 'active', ?, NULL, ?, ?, ?, ?, ?, ?)`,
      [
        input.id,
        input.provider,
        input.repo_path,
        input.repo_origin,
        input.branch,
        input.host,
        input.started_at,
        input.last_seen_at,
        input.transcript_path,
        input.metadata,
        input.target_project ?? null,
        JSON.stringify(input.active_repos ?? []),
        input.team_id ?? null,
        input.department_id ?? null,
      ],
    );
  }

  findSession(id: string): Promise<SessionRow | null> {
    return queryOne<SessionRow>(this.db, `SELECT * FROM sessions WHERE id = ?`, [id]);
  }

  /** 同 repo_path (作業ディレクトリ) の active session 一覧 (引数 id を除外) */
  findActivePeers(repoPath: string, excludeId: string): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions WHERE repo_path = ? AND status = 'active' AND id != ?
       ORDER BY started_at DESC`,
      [repoPath, excludeId],
    );
  }

  /** すべての active session 一覧 (停止 nudge 等の周期スキャン用) */
  findAllActive(): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(`SELECT * FROM sessions WHERE status = 'active' ORDER BY started_at DESC`);
  }

  /** 同 (repo_path, host) の lost session 一覧 (resume 候補) */
  findLostCandidates(repoPath: string, host: string): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions WHERE repo_path = ? AND host = ? AND status = 'lost'
       ORDER BY last_seen_at DESC`,
      [repoPath, host],
    );
  }

  listSessions(filter: {
    repo_origin?: string;
    host?: string;
    status?: SessionStatus;
    provider?: ProviderName;
    subsidiary_id?: string;
    team_id?: string;
    /** 所属部署で絞る (spec/feature/departments.md §7)。 */
    department_id?: string;
    /** 取得上限。 省略時は 200 (従来値)。 1..500 に丸める。 */
    limit?: number;
    /** 取得開始位置。 省略時は 0。 */
    offset?: number;
  }): Promise<SessionRow[]> {
    const limit = clampListLimit(filter.limit);
    const offset = clampListOffset(filter.offset);
    const where: string[] = [];
    const args: DbValue[] = [];
    if (filter.repo_origin) { where.push("repo_origin = ?"); args.push(filter.repo_origin); }
    if (filter.host)        { where.push("host = ?");        args.push(filter.host); }
    if (filter.status)      { where.push("status = ?");      args.push(filter.status); }
    if (filter.provider)    { where.push("provider = ?");    args.push(filter.provider); }
    if (filter.team_id)     { where.push("team_id = ?");     args.push(filter.team_id); }
    if (filter.department_id) { where.push("department_id = ?"); args.push(filter.department_id); }
    if (filter.subsidiary_id) {
      where.push("json_extract(metadata, '$.subsidiary_id') = ?");
      args.push(filter.subsidiary_id);
    }
    // started_at は秒粒度で同値になりうる。 offset ページングで重複 / 取りこぼしが
    // 出ないよう id を第 2 キーに置き、 全ページで順序を一意に固定する。
    const sql =
      `SELECT * FROM sessions ${where.length ? "WHERE " + where.join(" AND ") : ""} ` +
      `ORDER BY started_at DESC, id DESC LIMIT ? OFFSET ?`;
    return this.db.query<SessionRow>(sql, [...args, limit, offset]);
  }

  /** 表示する run に結び付きうる session だけを索引で引く (全行の LIKE 走査をしない、 FS-13)。 */
  listDelegationSessionsForRuns(runs: readonly DelegationRunLinkTarget[]): Promise<SessionRow[]> {
    return listDelegationSessionsForRuns(this.db, runs);
  }

  /** 1 run の明示リンクと旧形式の時刻窓候補だけを返す。 */
  listDelegationSessionsForRun(input: {
    runId: string;
    childSessionId: string | null;
    callName: string;
    createdAtMs: number;
  }): Promise<SessionRow[]> {
    const windowMs = 10 * 60 * 1000;
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions
       WHERE id = ?
          OR ${delegationRunIdExpr(this.db.kind)} = ?
          OR (
            ${delegationRunIdExpr(this.db.kind)} IS NULL
            AND ${delegationCallNameExpr(this.db.kind)} = ?
            AND started_at BETWEEN ? AND ?
          )
       ORDER BY started_at DESC`,
      [
        input.childSessionId,
        input.runId,
        input.callName,
        Math.ceil((input.createdAtMs - windowMs) / 1000),
        Math.floor((input.createdAtMs + windowMs) / 1000),
      ],
    );
  }

  async updateHeartbeat(id: string, ts: number): Promise<void> {
    if (this.heartbeatGate && !(await this.heartbeatGate.beat(id, ts))) return;
    await this.writeLastSeen(id, ts);
  }

  /** last_seen_at を間引かずに書く (sweeper が KVS の presence から DB を書き直すとき)。 */
  async writeLastSeen(id: string, ts: number): Promise<void> {
    await this.db.exec(`UPDATE sessions SET last_seen_at = ? WHERE id = ?`, [ts, id]);
  }

  async patchSession(
    id: string,
    patch: {
      current_task?: string | null;
      branch?: string;
      repo_path?: string;
      repo_origin?: string | null;
      transcript_path?: string | null;
      target_project?: string | null;
      active_repos?: string[];
      team_id?: string | null;
    },
  ): Promise<void> {
    const sets: string[] = [];
    const args: DbValue[] = [];
    if (patch.current_task !== undefined) { sets.push("current_task = ?"); args.push(patch.current_task); }
    if (patch.branch !== undefined)       { sets.push("branch = ?");       args.push(patch.branch); }
    if (patch.repo_path !== undefined)    { sets.push("repo_path = ?");    args.push(patch.repo_path); }
    if (patch.repo_origin !== undefined)  { sets.push("repo_origin = ?");  args.push(patch.repo_origin); }
    if (patch.transcript_path !== undefined) { sets.push("transcript_path = ?"); args.push(patch.transcript_path); }
    if (patch.target_project !== undefined) { sets.push("target_project = ?"); args.push(patch.target_project); }
    if (patch.active_repos !== undefined) { sets.push("active_repos = ?"); args.push(JSON.stringify(patch.active_repos)); }
    if (patch.team_id !== undefined)      { sets.push("team_id = ?");      args.push(patch.team_id); }
    if (sets.length === 0) return;
    args.push(id);
    await this.db.exec(`UPDATE sessions SET ${sets.join(", ")} WHERE id = ?`, args);
  }

  async setMetadata(id: string, metadata: string | null): Promise<void> {
    await this.db.exec(`UPDATE sessions SET metadata = ? WHERE id = ?`, [metadata, id]);
  }

  /**
   * Aggregate distinct hosts with session counts per status. Used by the
   * machines API to present a "what's running where" overview.
   */
  listMachines(): Promise<MachineSummaryRow[]> {
    return this.db.query<MachineSummaryRow>(
      `SELECT host,
              SUM(CASE WHEN status = 'active'    THEN 1 ELSE 0 END) AS active,
              SUM(CASE WHEN status = 'lost'      THEN 1 ELSE 0 END) AS lost,
              SUM(CASE WHEN status = 'ended'     THEN 1 ELSE 0 END) AS ended,
              SUM(CASE WHEN status = 'abandoned' THEN 1 ELSE 0 END) AS abandoned,
              MAX(last_seen_at) AS last_seen_at
         FROM sessions
        GROUP BY host
        ORDER BY MAX(last_seen_at) DESC`,
    );
  }

  /**
   * Shallow-merge `partial` into the session's existing metadata blob.
   * Keys present in `partial` overwrite; missing keys are preserved.
   * `null` value for a key DELETES that key. No-op when session is missing.
   *
   * Used by Lictor to publish its sidecar port after the pty/sidecar start
   * (the initial register happens BEFORE the sidecar is bound, so port is
   * not known yet).
   *
   * 読んでから書き戻すまでを 1 つの書き込みのトランザクションで行う (間に別の書き込みが入って上書きしない)。
   */
  mergeMetadata(id: string, partial: Record<string, unknown>): Promise<void> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new SessionsRepo(tx);
      const row = await repo.findSession(id);
      if (!row) return;
      await repo.setMetadata(id, JSON.stringify(mergeMetadataPatch(row.metadata, partial)));
    });
  }

  /** Atomic read-modify-write for bounded session-owned feature state. */
  updateMetadata(id: string, update: (current: Record<string, unknown>) => Record<string, unknown>): Promise<void> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new SessionsRepo(tx);
      const row = await repo.findSession(id);
      if (!row) throw new Error("session not found");
      const current: unknown = row.metadata ? JSON.parse(row.metadata) : {};
      if (!current || typeof current !== "object" || Array.isArray(current)) throw new Error("invalid session metadata");
      await repo.setMetadata(id, JSON.stringify(update(current as Record<string, unknown>)));
    });
  }

  async countEvents(sessionId: string): Promise<number> {
    const row = await queryOne<{ n: number }>(
      this.db, `SELECT COUNT(*) AS n FROM session_events WHERE session_id = ?`, [sessionId],
    );
    return row?.n ?? 0;
  }

  /**
   * `sinceTs` 以降に開始したチーム所属セッション数。
   * セッション終了時のコスト報告で「本日 N セッション中の 1 本」を示すのに使う。
   */
  async countTeamSessionsSince(teamId: string, sinceTs: number): Promise<number> {
    const row = await queryOne<{ n: number }>(
      this.db, `SELECT COUNT(*) AS n FROM sessions WHERE team_id = ? AND started_at >= ?`, [teamId, sinceTs],
    );
    return row?.n ?? 0;
  }

  /** started_at が [startTs, endTs) の session 集合. day_report 集計用. */
  listSessionsInRange(startTs: number, endTs: number): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions WHERE started_at >= ? AND started_at < ? ORDER BY started_at ASC`,
      [startTs, endTs],
    );
  }

  /**
   * last_seen_at が sinceTs (epoch 秒) 以降のセッションを返す。 コスト時間帯集計
   * (JSONL を時刻で漁る) の候補抽出に使う — started_at ではなく「直近に動いたか」で
   * 絞るので、 日跨ぎの長時間セッションも対象に入る。
   */
  listSessionsSeenSince(sinceTs: number): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions WHERE last_seen_at >= ? ORDER BY last_seen_at DESC LIMIT 1000`, [sinceTs],
    );
  }

  async setStatus(id: string, status: SessionStatus, ts: number, endedAt?: number): Promise<void> {
    await this.db.exec(
      `UPDATE sessions SET status = ?, last_seen_at = ?, ended_at = COALESCE(?, ended_at) WHERE id = ?`,
      [status, ts, endedAt ?? null, id],
    );
  }

  /**
   * active かつ last_seen_at が古い session のうち **WS 永続クライアントが繋がっていない** ものだけ返す.
   * ws_clients > 0 の session は「作業中」 と見なして lost 化対象から除外する
   * (考え事 / build / 入力待ちで hook が静止しても誤 lost を防ぐ).
   * API で動かす相談 (provider='consult-api') は接続を持たず、 相談者の発言を待つ間は静止するので、
   * 別の cutoff (`consultApiCutoff`、 既定は cutoff と同じ) で判定する。
   */
  findStaleActive(cutoff: number, consultApiCutoff: number = cutoff): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions
       WHERE status = 'active' AND ws_clients = 0
         AND last_seen_at < CASE WHEN provider = 'consult-api' THEN ? ELSE ? END`,
      [consultApiCutoff, cutoff],
    );
  }

  /**
   * API で動かす相談 (provider=consult-api) の初回指示の全文 (metadata の discord_startup_task) を、 transcript と
   * 同じ保存期間で消す (spec/feature/separate-account-session.md §6)。 始まりが cutoff より前のセッションが対象。
   */
  async clearConsultApiStartupTask(cutoffSec: number): Promise<number> {
    const { changes } = await this.db.exec(
      `UPDATE sessions SET metadata = ${dialectOf(this.db).jsonRemove("metadata", ["$.discord_startup_task"])}
       WHERE provider = 'consult-api' AND started_at < ? AND ${dialectOf(this.db).jsonValid("metadata")}
         AND ${dialectOf(this.db).jsonText("metadata", "$.discord_startup_task")} IS NOT NULL`,
      [cutoffSec],
    );
    return changes;
  }

  /** 指定 metadata key を持つ session を返す (状態は問わない。 予算切れの中断の一覧など)。 */
  listWithMetadataKey(key: string): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions
       WHERE ${dialectOf(this.db).jsonValid("metadata")}
         AND ${dialectOf(this.db).jsonTextAtParam("metadata", "?")} IS NOT NULL
       ORDER BY started_at DESC`,
      [dialectOf(this.db).jsonPathParam(`$.${key}`)],
    );
  }

  /** ended のまま指定 metadata key を保持し、traffic / WS が途絶えた session を返す。 */
  findStaleEndedWithMetadataKey(cutoff: number, key: string): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions
       WHERE status = 'ended'
         AND last_seen_at < ?
         AND ws_clients = 0
         AND ${dialectOf(this.db).jsonValid("metadata")}
         AND ${dialectOf(this.db).jsonTextAtParam("metadata", "?")} IS NOT NULL`,
      [cutoff, dialectOf(this.db).jsonPathParam(`$.${key}`)],
    );
  }

  /**
   * session-end 完了通知が来ないまま猶予を過ぎた ended session を返す。
   *
   * 判定基準は **マーカー自身の経過時間** で、`last_seen_at` には依存しない。
   * 残留した Lictor は生きている限り traffic を送り続けて `last_seen_at` を更新するため、
   * `last_seen_at` 基準では「回収が必要な唯一のケース (ラッパ生存)」で永久に条件が
   * 成立しない (2026-08-08 の残留 21 件はこれで数日間素通りした)。
   */
  findEndedWithPendingMarkerOlderThan(cutoff: number, key: string): Promise<SessionRow[]> {
    return this.db.query<SessionRow>(
      `SELECT * FROM sessions
       WHERE status = 'ended'
         AND ${dialectOf(this.db).jsonValid("metadata")}
         AND ${dialectOf(this.db).jsonNumber("metadata", `$.${key}`)} < ?`,
      [cutoff],
    );
  }

  // ─── WS persistent client (active 判定の主軸) ─────────
  //
  // 接続時に incrementWsClients、 切断時に decrementWsClients を呼ぶ.
  // ws_clients > 0 の session は sweeper の lost 判定から除外される.
  // 書き換えと読み直しは 1 文 (RETURNING) で行う。 2 文に分けると、 その間に別の接続・切断が挟まりうる。

  async incrementWsClients(sessionId: string): Promise<number> {
    const now = Math.floor(Date.now() / 1000);
    const row = await queryOne<{ ws_clients: number }>(
      this.db,
      `UPDATE sessions
          SET ws_clients = ws_clients + 1, last_seen_at = ?
        WHERE id = ?
        RETURNING ws_clients`,
      [now, sessionId],
    );
    return row?.ws_clients ?? 0;
  }

  async decrementWsClients(sessionId: string): Promise<number> {
    const now = Math.floor(Date.now() / 1000);
    // 二重減算で負数にならないよう CASE で 0 床を保証.
    const row = await queryOne<{ ws_clients: number }>(
      this.db,
      `UPDATE sessions
          SET ws_clients = CASE WHEN ws_clients > 0 THEN ws_clients - 1 ELSE 0 END,
              last_seen_at = ?
        WHERE id = ?
        RETURNING ws_clients`,
      [now, sessionId],
    );
    return row?.ws_clients ?? 0;
  }

  /**
   * 前のプロセスが残した ws_clients を 0 に戻す。 `live` には、 この時点で
   * このプロセスに接続済みの socket 数を渡す。 リセットは待受開始の後に走るので、
   * それより先につなぎ直したセッションまで 0 にしないよう、 同じ transaction で書き戻す。
   */
  resetAllWsClients(live: ReadonlyArray<readonly [string, number]> = []): Promise<number> {
    return inWriteTransaction(this.db, async (tx) => {
      const { changes } = await tx.exec(`UPDATE sessions SET ws_clients = 0 WHERE ws_clients > 0`);
      for (const [sessionId, count] of live) {
        if (count > 0) await tx.exec(`UPDATE sessions SET ws_clients = ? WHERE id = ?`, [count, sessionId]);
      }
      return changes;
    });
  }

  /** lost で last_seen_at が cutoff より古いものを abandoned 化 */
  async abandonLost(cutoff: number): Promise<number> {
    const { changes } = await this.db.exec(
      `UPDATE sessions SET status = 'abandoned' WHERE status = 'lost' AND last_seen_at < ?`,
      [cutoff],
    );
    return changes;
  }

  /**
   * lost / abandoned で last_seen_at が cutoff より古いセッションを完全削除 (events / reports / pending_tasks も)。
   * ws_clients > 0 (= agent-client の WS が生きている) の行は除外する — 行を消すと
   * reaper の保護が消え、 生きている lictor/claude の process tree が「記録なき孤児」
   * として tree-kill されるため (findStaleActive と同じ生存シグナルを尊重する)。
   * 対象の選び出しと削除は同じトランザクションで行う (間に WS がつながった行を消さない)。
   */
  purgeStale(cutoff: number): Promise<number> {
    return inWriteTransaction(this.db, async (tx) => {
      const ids = await tx.query<{ id: string }>(
        `SELECT id FROM sessions WHERE status IN ('lost', 'abandoned') AND last_seen_at < ? AND ws_clients = 0`,
        [cutoff],
      );
      if (ids.length === 0) return 0;
      const idList = ids.map((r) => r.id);
      const placeholder = idList.map(() => "?").join(",");
      await tx.exec(`DELETE FROM session_events  WHERE session_id IN (${placeholder})`, idList);
      await tx.exec(`DELETE FROM session_reports WHERE session_id IN (${placeholder})`, idList);
      await tx.exec(`DELETE FROM pending_tasks   WHERE session_id IN (${placeholder})`, idList);
      await endDiscordSessionChannelsOn(tx, idList);
      await tx.exec(`DELETE FROM sessions        WHERE id         IN (${placeholder})`, idList);
      return idList.length;
    });
  }

  // ─── session_events ─────────────────────────────────

  async appendEvent(input: { session_id: string; ts: number; kind: string; payload: object }): Promise<void> {
    await this.db.exec(
      `INSERT INTO session_events(session_id, ts, kind, payload) VALUES (?, ?, ?, ?)`,
      [input.session_id, input.ts, input.kind, JSON.stringify(input.payload)],
    );
  }

  recentEvents(sessionId: string, limit = 100): Promise<SessionEventRow[]> {
    return this.db.query<SessionEventRow>(
      `SELECT * FROM session_events WHERE session_id = ? ORDER BY ts DESC LIMIT ?`,
      [sessionId, limit],
    );
  }

  eventsByKind(sessionId: string, kind: string): Promise<SessionEventRow[]> {
    return this.db.query<SessionEventRow>(
      `SELECT * FROM session_events WHERE session_id = ? AND kind = ? ORDER BY ts DESC, id DESC`,
      [sessionId, kind],
    );
  }

  async latestEventsByKind(sessionIds: string[], kind: string): Promise<SessionEventRow[]> {
    if (sessionIds.length === 0) return [];
    const placeholders = sessionIds.map(() => "?").join(",");
    return this.db.query<SessionEventRow>(
      `SELECT e.*
         FROM session_events e
        WHERE e.kind = ?
          AND e.session_id IN (${placeholders})
          AND e.id = (
            SELECT e2.id
              FROM session_events e2
             WHERE e2.session_id = e.session_id
               AND e2.kind = ?
             ORDER BY e2.ts DESC, e2.id DESC
             LIMIT 1
          )
        ORDER BY e.ts DESC, e.id DESC`,
      [kind, ...sessionIds, kind],
    );
  }

  /**
   * 指定 session の指定 kind の最新 ts を返す. 該当無しは null.
   * idle 判定 (kind="prompt" の最終 ts と now の差) に使う.
   */
  async lastEventTsByKind(sessionId: string, kind: string): Promise<number | null> {
    const row = await queryOne<{ ts: number }>(
      this.db,
      `SELECT ts FROM session_events
       WHERE session_id = ? AND kind = ?
       ORDER BY ts DESC LIMIT 1`,
      [sessionId, kind],
    );
    return row?.ts ?? null;
  }

  allEvents(sessionId: string): Promise<SessionEventRow[]> {
    return this.db.query<SessionEventRow>(
      `SELECT * FROM session_events WHERE session_id = ? ORDER BY ts ASC`, [sessionId],
    );
  }

  async purgeEventsOlderThan(cutoff: number): Promise<number> {
    const { changes } = await this.db.exec(`DELETE FROM session_events WHERE ts < ?`, [cutoff]);
    return changes;
  }

  // ─── session_reports ────────────────────────────────

  async upsertReport(row: SessionReportRow): Promise<void> {
    await this.db.exec(
      `INSERT INTO session_reports(session_id, generated_at, summary_md, bullets, duration_sec, metadata)
       VALUES (?, ?, ?, ?, ?, ?)
       ON CONFLICT(session_id) DO UPDATE SET
         generated_at = excluded.generated_at,
         summary_md   = excluded.summary_md,
         bullets      = excluded.bullets,
         duration_sec = excluded.duration_sec,
         metadata     = excluded.metadata`,
      [row.session_id, row.generated_at, row.summary_md, row.bullets, row.duration_sec, row.metadata],
    );
  }

  findReport(sessionId: string): Promise<SessionReportRow | null> {
    return queryOne<SessionReportRow>(this.db, `SELECT * FROM session_reports WHERE session_id = ?`, [sessionId]);
  }

  listReports(limit = 30): Promise<SessionReportRow[]> {
    return this.db.query<SessionReportRow>(
      `SELECT * FROM session_reports ORDER BY generated_at DESC LIMIT ?`, [limit],
    );
  }

  /** 旧 per-session report は無意味なので truncate. day-report に統合された. */
  async truncateReports(): Promise<number> {
    const { changes } = await this.db.exec(`DELETE FROM session_reports`);
    return changes;
  }

  /** 単発レポート削除. human 操作用. */
  async deleteReport(sessionId: string): Promise<boolean> {
    const { changes } = await this.db.exec(`DELETE FROM session_reports WHERE session_id = ?`, [sessionId]);
    return changes > 0;
  }

  /** session 全件を削除 (truncate). user 指示で手動 reset 用. events / reports / pending_tasks も連動. */
  truncateAllSessions(): Promise<number> {
    return inWriteTransaction(this.db, async (tx) => {
      await tx.exec(`DELETE FROM session_events`);
      await tx.exec(`DELETE FROM session_reports`);
      await tx.exec(`DELETE FROM pending_tasks`);
      // archive API calls are deferred to the Discord reconcile after this atomic DB closure.
      await tx.exec(
        `UPDATE discord_session_channels
            SET status = 'ended', display_state = 'ended'
          WHERE status <> 'ended' OR display_state <> 'ended'`,
      );
      const { changes } = await tx.exec(`DELETE FROM sessions`);
      return changes;
    });
  }
}

/** metadata の JSON に partial を浅く重ねる。 値が null の key は消す。 壊れた JSON は空として扱う。 */
function mergeMetadataPatch(metadata: string | null, partial: Record<string, unknown>): Record<string, unknown> {
  let current: Record<string, unknown> = {};
  if (metadata) {
    try {
      const parsed = JSON.parse(metadata) as unknown;
      if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
        current = parsed as Record<string, unknown>;
      }
    } catch {
      // existing metadata is garbage — treat as empty rather than crash.
    }
  }
  for (const [k, v] of Object.entries(partial)) {
    if (v === null) delete current[k];
    else current[k] = v;
  }
  return current;
}
