/**
 * ローカルセッションのハーネス強制ゲート 監査ログ repository。
 *
 * 設計の要 (ユーザ確定 2026-06-27): 「ログを残して確認できること」が強制システムの
 * 検証層そのもの。 fail-closed で強制を保証する以上、 その保証が実際に効いたかを後から
 * 裏取りできる証跡が無いと意味がない。 よって全判定 (allow/deny/warn) を 1 行ずつ残す。
 *
 * 子会社の subsidiary_requests を踏襲。 対象が外部依頼ではなく自セッションの操作である点だけ違う。
 *
 * **重要**: 書き込み失敗は握りつぶさない ([[feedback_no_error_swallow]])。 証跡が落ちたら強制の
 * 保証も崩れるため、 record() は失敗時に例外を投げ、 呼び出し側 (gate) が stderr に surface する。
 */

import { dialectOf } from "./port/dialect.js";
import type { DbQueryable, DbValue } from "./port/types.js";
import { queryOne } from "./port/db-port.js";
import { randomUUID } from "node:crypto";

export type HarnessAuditEvent = "inject" | "gate" | "block" | "start_prompt" | "override";
export type HarnessAuditDecision = "allow" | "deny" | "warn";

export interface HarnessAuditRow {
  id: string;
  session_id: string;
  project: string;
  hook: string;
  event: HarnessAuditEvent;
  tool: string;
  action: string;
  repo: string;
  rule: string;
  decision: HarnessAuditDecision;
  reason: string;
  detail_json: string;
  ms: number;
  created_at: number;
}

export interface RecordHarnessAuditInput {
  session_id?: string;
  project?: string;
  hook?: string;
  event: HarnessAuditEvent;
  tool?: string;
  action?: string;
  /** 操作対象リポ root (max-repos の editedRepos 集計に使う)。 */
  repo?: string;
  rule?: string;
  decision: HarnessAuditDecision;
  reason?: string;
  detail?: unknown;
  ms?: number;
}

export interface ListHarnessAuditFilter {
  session_id?: string;
  decision?: HarnessAuditDecision;
  event?: HarnessAuditEvent;
  limit?: number;
}

export class HarnessAuditRepo {
  constructor(private readonly db: DbQueryable) {}

  async setNotification(id: string, state: "sent" | "failed"): Promise<void> {
    await this.db.exec(`UPDATE harness_session_audit SET detail_json = ${dialectOf(this.db).jsonSet("detail_json", [{ path: "$.notification", value: "?", type: "text" }])}
      WHERE id = ? AND hook LIKE 'consultation:%'`, [state, id]);
  }

  /**
   * 1 件記録する。 SQLite 書き込みが失敗したら例外を投げる (握りつぶさない)。
   * 監査が落ちることは強制の保証が崩れることなので、 呼び出し側が必ず気づくべき。
   */
  async record(input: RecordHarnessAuditInput): Promise<HarnessAuditRow> {
    const id = randomUUID();
    await this.db.exec(`
      INSERT INTO harness_session_audit(
        id, session_id, project, hook, event, tool, action, repo, rule,
        decision, reason, detail_json, ms, created_at
      ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `, [id,
      input.session_id ?? "",
      input.project ?? "",
      input.hook ?? "",
      input.event,
      input.tool ?? "",
      input.action ?? "",
      input.repo ?? "",
      input.rule ?? "",
      input.decision,
      input.reason ?? "",
      JSON.stringify(input.detail ?? {}),
      input.ms ?? 0,
      Date.now()]);
    return (await queryOne<HarnessAuditRow>(this.db, `SELECT * FROM harness_session_audit WHERE id = ?`, [id]))!;
  }

  /** 新しい順に取得。 session_id / decision / event で絞り込み可。 */
  async recent(filter: ListHarnessAuditFilter = {}): Promise<HarnessAuditRow[]> {
    const limit = Math.max(1, Math.min(1000, filter.limit ?? 100));
    const where: string[] = [];
    const params: DbValue[] = [];
    if (filter.session_id) { where.push("session_id = ?"); params.push(filter.session_id); }
    if (filter.decision) { where.push("decision = ?"); params.push(filter.decision); }
    if (filter.event) { where.push("event = ?"); params.push(filter.event); }
    const clause = where.length ? `WHERE ${where.join(" AND ")}` : "";
    // created_at が同一 ms でも挿入順で決定的に新しい順を返すため rowid を tiebreaker にする。
    return await this.db.query<HarnessAuditRow>(`SELECT * FROM harness_session_audit ${clause} ORDER BY created_at DESC, rowid DESC LIMIT ?`, [...params, limit]);
  }

  /** decision 別の件数集計 (確認用サマリ)。 */
  async summary(sinceMs = 0): Promise<{ decision: HarnessAuditDecision; count: number }[]> {
    return await this.db.query<{ decision: HarnessAuditDecision; count: number }>(`SELECT decision, COUNT(*) as count FROM harness_session_audit WHERE created_at >= ? GROUP BY decision`, [sinceMs]);
  }

  /**
   * 当該セッションでこれまでに編集ツール (Edit/Write/MultiEdit/NotebookEdit) が触った
   * 異なるリポ root の集合。 max-repos 述語へ供給する editedRepos の状態源 (監査ログ = 状態)。
   * session_id が空なら蓄積できないので空配列。
   */
  async distinctEditedRepos(session_id: string): Promise<string[]> {
    if (!session_id) return [];
    const rows = await this.db.query<{ repo: string }>(`SELECT DISTINCT repo FROM harness_session_audit
           WHERE session_id = ? AND repo <> ''
             AND tool IN ('Edit', 'Write', 'MultiEdit', 'NotebookEdit')`, [session_id]);
    return rows.map((r) => r.repo);
  }

  /**
   * 当該セッションで編集ツールが触ったファイルパス (action 列) の集合。
   * harness local policy の editedFiles 供給用。 gate はツール実行ごとに呼ばれるため、
   * 旧実装の `recent({limit:1000})` (全カラム 1000 行を毎回取得・~200ms) を置き換え、
   * (session_id, tool) index に乗る 1 カラムの DISTINCT だけにする。
   */
  async editedFilePaths(session_id: string): Promise<string[]> {
    if (!session_id) return [];
    const rows = await this.db.query<{ action: string }>(`SELECT DISTINCT action FROM harness_session_audit
           WHERE session_id = ? AND action <> ''
             AND tool IN ('Edit', 'Write', 'MultiEdit', 'NotebookEdit')`, [session_id]);
    return rows.map((r) => r.action);
  }
}
