// @spec ハーネス信頼性の実装境界
/**
 * sessions / session_events / session_reports の DB アクセス層.
 */

import type Database from "better-sqlite3";
import { endDiscordSessionChannels } from "./discord-repo.js";
import { clampListLimit, clampListOffset } from "./list-limit.js";
import { listDelegationSessionsForRuns, type DelegationRunLinkTarget } from "./delegation-session-links-query.js";
import type {
  ProviderName,
  SessionEventRow,
  SessionReportRow,
  SessionRow,
  SessionStatus,
} from "../shared/types.js";

export class SessionsRepo {
  constructor(private readonly db: Database.Database) {}

  /** Commit an inspected binding and its evidence together; never overwrite a newer declaration. */
  commitImplementationBinding(input: {
    expected: Pick<SessionRow, "id" | "status" | "repo_path" | "repo_origin" | "branch" | "current_task" | "target_project">;
    patch: { current_task: string; branch: string; repo_path: string; repo_origin: string | null;
      target_project: string; active_repos: string[] };
    metadata: Record<string, unknown>;
    event: { ts: number; payload: Record<string, unknown> };
  }): boolean {
    return this.db.transaction(() => {
      const current = this.findSession(input.expected.id);
      if (!current || current.status !== "active" || input.expected.status !== "active"
        || current.repo_path !== input.expected.repo_path || current.repo_origin !== input.expected.repo_origin
        || current.branch !== input.expected.branch || current.current_task !== input.expected.current_task
        || current.target_project !== input.expected.target_project) return false;
      this.patchSession(current.id, input.patch);
      this.mergeMetadata(current.id, input.metadata);
      this.appendEvent({ session_id: current.id, kind: "implementation.tool.bind", ...input.event });
      return true;
    }).immediate();
  }

  /** Move a finished checkout registration home; a registration changed meanwhile is left alone. */
  restoreCheckoutRegistration(input: {
    id: string;
    expected: { repo_path: string; branch: string | null };
    next: { repo_path: string; branch: string };
    ts: number;
  }): boolean {
    return this.db.transaction(() => {
      const current = this.findSession(input.id);
      if (!current || current.status !== "active" || current.repo_path !== input.expected.repo_path
        || current.branch !== input.expected.branch) return false;
      this.patchSession(current.id, { repo_path: input.next.repo_path, branch: input.next.branch });
      this.appendEvent({ session_id: current.id, ts: input.ts, kind: "harness.task_branch.restored",
        payload: { from: input.expected, to: input.next } });
      return true;
    }).immediate();
  }

  // ─── sessions ───────────────────────────────────────

  insertSession(input: {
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
  }): void {
    this.db
      .prepare(
        `INSERT INTO sessions(
          id, provider, repo_path, repo_origin, branch, host,
          started_at, ended_at, status, last_seen_at, current_task,
          transcript_path, metadata, target_project, active_repos, team_id, department_id
        ) VALUES (?, ?, ?, ?, ?, ?, ?, NULL, 'active', ?, NULL, ?, ?, ?, ?, ?, ?)`,
      )
      .run(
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
      );
  }

  findSession(id: string): SessionRow | null {
    return (
      (this.db.prepare(`SELECT * FROM sessions WHERE id = ?`).get(id) as SessionRow | undefined) ??
      null
    );
  }

  /** 同 repo_path (作業ディレクトリ) の active session 一覧 (引数 id を除外) */
  findActivePeers(repoPath: string, excludeId: string): SessionRow[] {
    return this.db
      .prepare(
        `SELECT * FROM sessions WHERE repo_path = ? AND status = 'active' AND id != ?
         ORDER BY started_at DESC`,
      )
      .all(repoPath, excludeId) as SessionRow[];
  }

  /** すべての active session 一覧 (停止 nudge 等の周期スキャン用) */
  findAllActive(): SessionRow[] {
    return this.db
      .prepare(`SELECT * FROM sessions WHERE status = 'active' ORDER BY started_at DESC`)
      .all() as SessionRow[];
  }

  /** 同 (repo_path, host) の lost session 一覧 (resume 候補) */
  findLostCandidates(repoPath: string, host: string): SessionRow[] {
    return this.db
      .prepare(
        `SELECT * FROM sessions WHERE repo_path = ? AND host = ? AND status = 'lost'
         ORDER BY last_seen_at DESC`,
      )
      .all(repoPath, host) as SessionRow[];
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
  }): SessionRow[] {
    const limit = clampListLimit(filter.limit);
    const offset = clampListOffset(filter.offset);
    const where: string[] = [];
    const args: unknown[] = [];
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
    return this.db.prepare(sql).all(...args, limit, offset) as SessionRow[];
  }

  /** 表示する run に結び付きうる session だけを索引で引く (全行の LIKE 走査をしない、 FS-13)。 */
  listDelegationSessionsForRuns(runs: readonly DelegationRunLinkTarget[]): SessionRow[] {
    return listDelegationSessionsForRuns(this.db, runs);
  }

  /** 1 run の明示リンクと旧形式の時刻窓候補だけを返す。 */
  listDelegationSessionsForRun(input: {
    runId: string;
    childSessionId: string | null;
    callName: string;
    createdAtMs: number;
  }): SessionRow[] {
    const windowMs = 10 * 60 * 1000;
    return this.db.prepare(
      `SELECT * FROM sessions
       WHERE id = @childSessionId
          OR CASE WHEN json_valid(metadata) THEN
            (
              CASE WHEN json_type(metadata, '$.delegation_run_id') = 'text'
                THEN NULLIF(trim(json_extract(metadata, '$.delegation_run_id')), '')
              END = @runId
              OR (
                CASE WHEN json_type(metadata, '$.delegation_run_id') = 'text'
                  THEN NULLIF(trim(json_extract(metadata, '$.delegation_run_id')), '')
                END IS NULL
                AND CASE WHEN json_type(metadata, '$.delegation_call_name') = 'text'
                  THEN NULLIF(trim(json_extract(metadata, '$.delegation_call_name')), '')
                END = @callName
                AND started_at BETWEEN @startedAfter AND @startedBefore
              )
            )
          ELSE 0 END
       ORDER BY started_at DESC`,
    ).all({
      runId: input.runId,
      childSessionId: input.childSessionId,
      callName: input.callName,
      startedAfter: Math.ceil((input.createdAtMs - windowMs) / 1000),
      startedBefore: Math.floor((input.createdAtMs + windowMs) / 1000),
    }) as SessionRow[];
  }

  updateHeartbeat(id: string, ts: number): void {
    this.db.prepare(`UPDATE sessions SET last_seen_at = ? WHERE id = ?`).run(ts, id);
  }

  patchSession(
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
  ): void {
    const sets: string[] = [];
    const args: unknown[] = [];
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
    this.db.prepare(`UPDATE sessions SET ${sets.join(", ")} WHERE id = ?`).run(...args);
  }

  setMetadata(id: string, metadata: string | null): void {
    this.db.prepare(`UPDATE sessions SET metadata = ? WHERE id = ?`).run(metadata, id);
  }

  /**
   * Aggregate distinct hosts with session counts per status. Used by the
   * machines API to present a "what's running where" overview.
   */
  listMachines(): Array<{
    host: string;
    active: number;
    lost: number;
    ended: number;
    abandoned: number;
    last_seen_at: number;
  }> {
    return this.db
      .prepare(
        `SELECT host,
                SUM(CASE WHEN status = 'active'    THEN 1 ELSE 0 END) AS active,
                SUM(CASE WHEN status = 'lost'      THEN 1 ELSE 0 END) AS lost,
                SUM(CASE WHEN status = 'ended'     THEN 1 ELSE 0 END) AS ended,
                SUM(CASE WHEN status = 'abandoned' THEN 1 ELSE 0 END) AS abandoned,
                MAX(last_seen_at) AS last_seen_at
           FROM sessions
          GROUP BY host
          ORDER BY MAX(last_seen_at) DESC`,
      )
      .all() as Array<{
        host: string;
        active: number;
        lost: number;
        ended: number;
        abandoned: number;
        last_seen_at: number;
      }>;
  }

  /**
   * Shallow-merge `partial` into the session's existing metadata blob.
   * Keys present in `partial` overwrite; missing keys are preserved.
   * `null` value for a key DELETES that key. No-op when session is missing.
   *
   * Used by Lictor to publish its sidecar port after the pty/sidecar start
   * (the initial register happens BEFORE the sidecar is bound, so port is
   * not known yet).
   */
  mergeMetadata(id: string, partial: Record<string, unknown>): void {
    const row = this.findSession(id);
    if (!row) return;
    let current: Record<string, unknown> = {};
    if (row.metadata) {
      try {
        const parsed = JSON.parse(row.metadata) as unknown;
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
    this.setMetadata(id, JSON.stringify(current));
  }

  /** Atomic read-modify-write for bounded session-owned feature state. */
  updateMetadata(id: string, update: (current: Record<string, unknown>) => Record<string, unknown>): void {
    this.db.transaction(() => {
      const row = this.findSession(id);
      if (!row) throw new Error("session not found");
      const current: unknown = row.metadata ? JSON.parse(row.metadata) : {};
      if (!current || typeof current !== "object" || Array.isArray(current)) throw new Error("invalid session metadata");
      this.setMetadata(id, JSON.stringify(update(current as Record<string, unknown>)));
    }).immediate();
  }

  countEvents(sessionId: string): number {
    const r = this.db
      .prepare(`SELECT COUNT(*) AS n FROM session_events WHERE session_id = ?`)
      .get(sessionId) as { n: number };
    return r.n;
  }

  /**
   * `sinceTs` 以降に開始したチーム所属セッション数。
   * セッション終了時のコスト報告で「本日 N セッション中の 1 本」を示すのに使う。
   */
  countTeamSessionsSince(teamId: string, sinceTs: number): number {
    const r = this.db
      .prepare(`SELECT COUNT(*) AS n FROM sessions WHERE team_id = ? AND started_at >= ?`)
      .get(teamId, sinceTs) as { n: number };
    return r.n;
  }

  /** started_at が [startTs, endTs) の session 集合. day_report 集計用. */
  listSessionsInRange(startTs: number, endTs: number): SessionRow[] {
    return this.db
      .prepare(
        `SELECT * FROM sessions WHERE started_at >= ? AND started_at < ? ORDER BY started_at ASC`,
      )
      .all(startTs, endTs) as SessionRow[];
  }

  /**
   * last_seen_at が sinceTs (epoch 秒) 以降のセッションを返す。 コスト時間帯集計
   * (JSONL を時刻で漁る) の候補抽出に使う — started_at ではなく「直近に動いたか」で
   * 絞るので、 日跨ぎの長時間セッションも対象に入る。
   */
  listSessionsSeenSince(sinceTs: number): SessionRow[] {
    return this.db
      .prepare(`SELECT * FROM sessions WHERE last_seen_at >= ? ORDER BY last_seen_at DESC LIMIT 1000`)
      .all(sinceTs) as SessionRow[];
  }

  setStatus(id: string, status: SessionStatus, ts: number, endedAt?: number): void {
    this.db
      .prepare(
        `UPDATE sessions SET status = ?, last_seen_at = ?, ended_at = COALESCE(?, ended_at) WHERE id = ?`,
      )
      .run(status, ts, endedAt ?? null, id);
  }

  /** active で last_seen_at が cutoff より古いものを返す */
  /**
   * active かつ last_seen_at が古い session のうち **WS 永続クライアントが繋がっていない** ものだけ返す.
   * ws_clients > 0 の session は「作業中」 と見なして lost 化対象から除外する
   * (考え事 / build / 入力待ちで hook が静止しても誤 lost を防ぐ).
   * API で動かす相談 (provider='consult-api') は接続を持たず、 相談者の発言を待つ間は静止するので、
   * 別の cutoff (`consultApiCutoff`、 既定は cutoff と同じ) で判定する。
   */
  findStaleActive(cutoff: number, consultApiCutoff: number = cutoff): SessionRow[] {
    return this.db
      .prepare(
        `SELECT * FROM sessions
         WHERE status = 'active' AND ws_clients = 0
           AND last_seen_at < CASE WHEN provider = 'consult-api' THEN ? ELSE ? END`,
      )
      .all(consultApiCutoff, cutoff) as SessionRow[];
  }

  /**
   * API で動かす相談 (provider=consult-api) の初回指示の全文 (metadata の discord_startup_task) を、 transcript と
   * 同じ保存期間で消す (spec/feature/separate-account-session.md §6)。 始まりが cutoff より前のセッションが対象。
   */
  clearConsultApiStartupTask(cutoffSec: number): number {
    return this.db
      .prepare(
        `UPDATE sessions SET metadata = json_remove(metadata, '$.discord_startup_task')
         WHERE provider = 'consult-api' AND started_at < ? AND json_valid(metadata)
           AND json_extract(metadata, '$.discord_startup_task') IS NOT NULL`,
      )
      .run(cutoffSec).changes;
  }

  /** 指定 metadata key を持つ session を返す (状態は問わない。 予算切れの中断の一覧など)。 */
  listWithMetadataKey(key: string): SessionRow[] {
    return this.db
      .prepare(
        `SELECT * FROM sessions
         WHERE json_valid(metadata)
           AND json_extract(metadata, ?) IS NOT NULL
         ORDER BY started_at DESC`,
      )
      .all(`$.${key}`) as SessionRow[];
  }

  /** ended のまま指定 metadata key を保持し、traffic / WS が途絶えた session を返す。 */
  findStaleEndedWithMetadataKey(cutoff: number, key: string): SessionRow[] {
    return this.db
      .prepare(
        `SELECT * FROM sessions
         WHERE status = 'ended'
           AND last_seen_at < ?
           AND ws_clients = 0
           AND json_valid(metadata)
           AND json_extract(metadata, ?) IS NOT NULL`,
      )
      .all(cutoff, `$.${key}`) as SessionRow[];
  }

  /**
   * session-end 完了通知が来ないまま猶予を過ぎた ended session を返す。
   *
   * 判定基準は **マーカー自身の経過時間** で、`last_seen_at` には依存しない。
   * 残留した Lictor は生きている限り traffic を送り続けて `last_seen_at` を更新するため、
   * `last_seen_at` 基準では「回収が必要な唯一のケース (ラッパ生存)」で永久に条件が
   * 成立しない (2026-08-08 の残留 21 件はこれで数日間素通りした)。
   */
  findEndedWithPendingMarkerOlderThan(cutoff: number, key: string): SessionRow[] {
    return this.db
      .prepare(
        `SELECT * FROM sessions
         WHERE status = 'ended'
           AND json_valid(metadata)
           AND json_extract(metadata, ?) IS NOT NULL
           AND json_extract(metadata, ?) < ?`,
      )
      .all(`$.${key}`, `$.${key}`, cutoff) as SessionRow[];
  }

  // ─── WS persistent client (active 判定の主軸) ─────────
  //
  // 接続時に incrementWsClients、 切断時に decrementWsClients を呼ぶ.
  // ws_clients > 0 の session は sweeper の lost 判定から除外される.

  incrementWsClients(sessionId: string): number {
    const now = Math.floor(Date.now() / 1000);
    const r = this.db
      .prepare(
        `UPDATE sessions
           SET ws_clients = ws_clients + 1, last_seen_at = ?
         WHERE id = ?`,
      )
      .run(now, sessionId);
    if (Number(r.changes ?? 0) === 0) return 0;
    const row = this.db
      .prepare(`SELECT ws_clients FROM sessions WHERE id = ?`)
      .get(sessionId) as { ws_clients: number } | undefined;
    return row?.ws_clients ?? 0;
  }

  decrementWsClients(sessionId: string): number {
    const now = Math.floor(Date.now() / 1000);
    // 二重減算で負数にならないよう CASE で 0 床を保証.
    const r = this.db
      .prepare(
        `UPDATE sessions
           SET ws_clients = CASE WHEN ws_clients > 0 THEN ws_clients - 1 ELSE 0 END,
               last_seen_at = ?
         WHERE id = ?`,
      )
      .run(now, sessionId);
    if (Number(r.changes ?? 0) === 0) return 0;
    const row = this.db
      .prepare(`SELECT ws_clients FROM sessions WHERE id = ?`)
      .get(sessionId) as { ws_clients: number } | undefined;
    return row?.ws_clients ?? 0;
  }

  /** プロセス再起動時に in-memory の WS 接続が消えた状態を反映するため、 全 session の ws_clients を 0 にリセット. */
  /**
   * 前のプロセスが残した ws_clients を 0 に戻す。 `live` には、 この時点で
   * このプロセスに接続済みの socket 数を渡す。 リセットは待受開始の後に走るので、
   * それより先につなぎ直したセッションまで 0 にしないよう、 同じ transaction で書き戻す。
   */
  resetAllWsClients(live: ReadonlyArray<readonly [string, number]> = []): number {
    const reset = this.db.prepare(`UPDATE sessions SET ws_clients = 0 WHERE ws_clients > 0`);
    const restore = this.db.prepare(`UPDATE sessions SET ws_clients = ? WHERE id = ?`);
    return this.db.transaction(() => {
      const changes = Number(reset.run().changes ?? 0);
      for (const [sessionId, count] of live) if (count > 0) restore.run(count, sessionId);
      return changes;
    })();
  }

  /** lost で last_seen_at が cutoff より古いものを abandoned 化 */
  abandonLost(cutoff: number): number {
    const r = this.db
      .prepare(
        `UPDATE sessions SET status = 'abandoned' WHERE status = 'lost' AND last_seen_at < ?`,
      )
      .run(cutoff);
    return Number(r.changes ?? 0);
  }

  /**
   * lost / abandoned で last_seen_at が cutoff より古いセッションを完全削除 (events / reports / pending_tasks も)。
   * ws_clients > 0 (= agent-client の WS が生きている) の行は除外する — 行を消すと
   * reaper の保護が消え、 生きている lictor/claude の process tree が「記録なき孤児」
   * として tree-kill されるため (findStaleActive と同じ生存シグナルを尊重する)。
   */
  purgeStale(cutoff: number): number {
    const ids = this.db
      .prepare(
        `SELECT id FROM sessions WHERE status IN ('lost', 'abandoned') AND last_seen_at < ? AND ws_clients = 0`,
      )
      .all(cutoff) as Array<{ id: string }>;
    if (ids.length === 0) return 0;
    const idList = ids.map((r) => r.id);
    const placeholder = idList.map(() => "?").join(",");
    const tx = this.db.transaction((args: string[]) => {
      this.db.prepare(`DELETE FROM session_events  WHERE session_id IN (${placeholder})`).run(...args);
      this.db.prepare(`DELETE FROM session_reports WHERE session_id IN (${placeholder})`).run(...args);
      this.db.prepare(`DELETE FROM pending_tasks   WHERE session_id IN (${placeholder})`).run(...args);
      endDiscordSessionChannels(this.db, args);
      this.db.prepare(`DELETE FROM sessions        WHERE id         IN (${placeholder})`).run(...args);
    });
    tx(idList);
    return idList.length;
  }

  // ─── session_events ─────────────────────────────────

  appendEvent(input: { session_id: string; ts: number; kind: string; payload: object }): void {
    this.db
      .prepare(
        `INSERT INTO session_events(session_id, ts, kind, payload) VALUES (?, ?, ?, ?)`,
      )
      .run(input.session_id, input.ts, input.kind, JSON.stringify(input.payload));
  }

  recentEvents(sessionId: string, limit = 100): SessionEventRow[] {
    return this.db
      .prepare(
        `SELECT * FROM session_events WHERE session_id = ? ORDER BY ts DESC LIMIT ?`,
      )
      .all(sessionId, limit) as SessionEventRow[];
  }

  eventsByKind(sessionId: string, kind: string): SessionEventRow[] {
    return this.db
      .prepare(
        `SELECT * FROM session_events WHERE session_id = ? AND kind = ? ORDER BY ts DESC, id DESC`,
      )
      .all(sessionId, kind) as SessionEventRow[];
  }

  latestEventsByKind(sessionIds: string[], kind: string): SessionEventRow[] {
    if (sessionIds.length === 0) return [];
    const placeholders = sessionIds.map(() => "?").join(",");
    return this.db
      .prepare(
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
      )
      .all(kind, ...sessionIds, kind) as SessionEventRow[];
  }

  /**
   * 指定 session の指定 kind の最新 ts を返す. 該当無しは null.
   * idle 判定 (kind="prompt" の最終 ts と now の差) に使う.
   */
  lastEventTsByKind(sessionId: string, kind: string): number | null {
    const row = this.db
      .prepare(
        `SELECT ts FROM session_events
         WHERE session_id = ? AND kind = ?
         ORDER BY ts DESC LIMIT 1`,
      )
      .get(sessionId, kind) as { ts: number } | undefined;
    return row?.ts ?? null;
  }

  allEvents(sessionId: string): SessionEventRow[] {
    return this.db
      .prepare(`SELECT * FROM session_events WHERE session_id = ? ORDER BY ts ASC`)
      .all(sessionId) as SessionEventRow[];
  }

  purgeEventsOlderThan(cutoff: number): number {
    const r = this.db
      .prepare(`DELETE FROM session_events WHERE ts < ?`)
      .run(cutoff);
    return Number(r.changes ?? 0);
  }

  // ─── session_reports ────────────────────────────────

  upsertReport(row: SessionReportRow): void {
    this.db
      .prepare(
        `INSERT INTO session_reports(session_id, generated_at, summary_md, bullets, duration_sec, metadata)
         VALUES (?, ?, ?, ?, ?, ?)
         ON CONFLICT(session_id) DO UPDATE SET
           generated_at = excluded.generated_at,
           summary_md   = excluded.summary_md,
           bullets      = excluded.bullets,
           duration_sec = excluded.duration_sec,
           metadata     = excluded.metadata`,
      )
      .run(
        row.session_id,
        row.generated_at,
        row.summary_md,
        row.bullets,
        row.duration_sec,
        row.metadata,
      );
  }

  findReport(sessionId: string): SessionReportRow | null {
    return (
      (this.db
        .prepare(`SELECT * FROM session_reports WHERE session_id = ?`)
        .get(sessionId) as SessionReportRow | undefined) ?? null
    );
  }

  listReports(limit = 30): SessionReportRow[] {
    return this.db
      .prepare(`SELECT * FROM session_reports ORDER BY generated_at DESC LIMIT ?`)
      .all(limit) as SessionReportRow[];
  }

  /** 旧 per-session report は無意味なので truncate. day-report に統合された. */
  truncateReports(): number {
    const r = this.db.prepare(`DELETE FROM session_reports`).run();
    return Number(r.changes ?? 0);
  }

  /** 単発レポート削除. human 操作用. */
  deleteReport(sessionId: string): boolean {
    const r = this.db.prepare(`DELETE FROM session_reports WHERE session_id = ?`).run(sessionId);
    return Number(r.changes ?? 0) > 0;
  }

  /** session 全件を削除 (truncate). user 指示で手動 reset 用. events / reports / pending_tasks も連動. */
  truncateAllSessions(): number {
    const tx = this.db.transaction(() => {
      this.db.prepare(`DELETE FROM session_events`).run();
      this.db.prepare(`DELETE FROM session_reports`).run();
      this.db.prepare(`DELETE FROM pending_tasks`).run();
      // archive API calls are deferred to the Discord reconcile after this atomic DB closure.
      this.db.prepare(
        `UPDATE discord_session_channels
            SET status = 'ended', display_state = 'ended'
          WHERE status <> 'ended' OR display_state <> 'ended'`,
      ).run();
      const r = this.db.prepare(`DELETE FROM sessions`).run();
      return Number(r.changes ?? 0);
    });
    return tx();
  }
}
