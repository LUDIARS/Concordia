/**
 * GitHub Issue ワークフローの run 台帳。
 *
 * webhook とポーリングの二重受信、 プロセス再起動を跨いだ追跡、 「どこで止まったか」の
 * 説明責任をこの 1 テーブルで持つ。 状態遷移の判断は github/ 側 (SRP — ここは CRUD)。
 *
 * @implements spec/feature/github-issue-workflow.md — 状態
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable } from "./port/types.js";
import { queryOne, inWriteTransaction } from "./port/db-port.js";

/** @implements spec/feature/github-issue-workflow.md — 状態 */
export const GITHUB_ISSUE_RUN_STATUSES = [
  "queued",
  "ready",
  "dispatching",
  "dispatch_unknown",
  "awaiting_approval",
  "running",
  "pr_submitted",
  "review_passed",
  "published",
  "skipped",
  "failed",
] as const;

export type GithubIssueRunStatus = (typeof GITHUB_ISSUE_RUN_STATUSES)[number];

/** これ以上進まない状態。 retry だけが次を作れる。 */
export const GITHUB_ISSUE_RUN_TERMINAL: readonly GithubIssueRunStatus[] = [
  "published",
  "skipped",
  "failed",
];

export interface GithubIssueRunRow {
  id: string;
  repo_origin: string;
  issue_number: number;
  issue_title: string;
  issue_url: string;
  label: string;
  actor: string;
  issue_author: string;
  issue_body_sha256: string | null;
  project_code: string | null;
  repo_path: string;
  branch: string;
  status: GithubIssueRunStatus;
  delegation_run_id: string | null;
  local_pr_id: string | null;
  github_pr_url: string | null;
  detail: string | null;
  created_at: number;
  updated_at: number;
}

export interface GithubIssueRunCreate {
  /** 起票者。 実行者 (ラベルを付けた人) と別人のことがある。 */
  issueAuthor: string;
  /** Hash of the exact accepted external body, used to verify crash recovery without storing it in SQLite. */
  issueBodySha256?: string | null;
  repoOrigin: string;
  issueNumber: number;
  issueTitle: string;
  issueUrl: string;
  label: string;
  actor: string;
  projectCode: string | null;
  repoPath: string;
  branch: string;
}

export interface GithubIssueRunPatch {
  status?: GithubIssueRunStatus;
  delegationRunId?: string | null;
  localPrId?: string | null;
  githubPrUrl?: string | null;
  detail?: string | null;
}

export interface GithubIssueRunsRepo {
  /** 既に同じ Issue の run があれば作らずに `null` を返す (二重起動しない)。 */
  create(input: GithubIssueRunCreate, status?: GithubIssueRunStatus, now?: number): Promise<GithubIssueRunRow | null>;
  find(id: string): Promise<GithubIssueRunRow | null>;
  findByIssue(repoOrigin: string, issueNumber: number, label: string): Promise<GithubIssueRunRow | null>;
  list(filter?: { statuses?: readonly GithubIssueRunStatus[]; limit?: number }): Promise<GithubIssueRunRow[]>;
  update(id: string, patch: GithubIssueRunPatch, now?: number): Promise<GithubIssueRunRow | null>;
  /** 現在状態が一致したときだけ更新する。 承認操作同士の競合を 1 件だけに絞る。 */
  updateIfStatus(
    id: string,
    expectedStatus: GithubIssueRunStatus,
    patch: GithubIssueRunPatch,
    now?: number,
  ): Promise<GithubIssueRunRow | null>;
  /** 終端 run を消して同じ Issue を作り直せるようにする (retry)。 */
  remove(id: string): Promise<boolean>;
}

export function makeGithubIssueRunsRepo(db: DbQueryable): GithubIssueRunsRepo {
  const findOn = (q: DbQueryable, id: string): Promise<GithubIssueRunRow | null> =>
    queryOne<GithubIssueRunRow>(q, "SELECT * FROM github_issue_runs WHERE id = ?", [id]);
  const findByIssueOn = (q: DbQueryable, repoOrigin: string, issueNumber: number, label: string): Promise<GithubIssueRunRow | null> =>
    queryOne<GithubIssueRunRow>(q, `SELECT * FROM github_issue_runs
     WHERE repo_origin = ? COLLATE NOCASE AND issue_number = ? AND label = ?`, [repoOrigin, issueNumber, label]);
  const find = (id: string): Promise<GithubIssueRunRow | null> => findOn(db, id);

  /** @implements spec/feature/github-issue-workflow.md — 状態 */
  const updateMatching = async (
    id: string,
    patch: GithubIssueRunPatch,
    now: number,
    expectedStatus?: GithubIssueRunStatus,
  ): Promise<GithubIssueRunRow | null> => {
    const sets: string[] = [];
    const values: Array<string | number | null> = [];
    const push = (column: string, value: string | number | null): void => {
      sets.push(`${column} = ?`);
      values.push(value);
    };
    if (patch.status !== undefined) push("status", patch.status);
    if (patch.delegationRunId !== undefined) push("delegation_run_id", patch.delegationRunId);
    if (patch.localPrId !== undefined) push("local_pr_id", patch.localPrId);
    if (patch.githubPrUrl !== undefined) push("github_pr_url", patch.githubPrUrl);
    if (patch.detail !== undefined) push("detail", patch.detail);
    if (sets.length === 0) {
      const current = await find(id);
      return expectedStatus === undefined || current?.status === expectedStatus ? current : null;
    }
    push("updated_at", now);
    const statusClause = expectedStatus === undefined ? "" : " AND status = ?";
    const statusValues = expectedStatus === undefined ? [] : [expectedStatus];
    const info = await db.exec(`UPDATE github_issue_runs SET ${sets.join(", ")} WHERE id = ?${statusClause}`, [...values, id, ...statusValues]);
    return info.changes === 0 ? null : await find(id);
  };

  return {
    async create(input, status = "queued", now = Date.now()) {
      // 検査と INSERT を 1 transaction に閉じる。 webhook とポーリングが同時に同じ Issue を
      // 見たとき、 別 statement のままだと両方が「未登録」を見て 2 本走る。
      return inWriteTransaction(db, async (tx): Promise<GithubIssueRunRow | null> => {
        const existing = await findByIssueOn(tx, input.repoOrigin, input.issueNumber, input.label);
        if (existing) return null;
        const id = randomUUID();
        await tx.exec(`
          INSERT INTO github_issue_runs(
            id, repo_origin, issue_number, issue_title, issue_url, label, actor, issue_author,
            issue_body_sha256, project_code, repo_path, branch, status, delegation_run_id, local_pr_id,
            github_pr_url, detail, created_at, updated_at
          ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, NULL, NULL, NULL, NULL, ?, ?)
        `, [id,
          input.repoOrigin,
          input.issueNumber,
          input.issueTitle,
          input.issueUrl,
          input.label,
          input.actor,
          // 起票者が読めない payload もありうる。 空文字で残し、 承認画面で「不明」と分かるようにする。
          input.issueAuthor ?? "",
          input.issueBodySha256 ?? null,
          input.projectCode,
          input.repoPath,
          input.branch,
          status,
          now,
          now]);
        return findOn(tx, id);
      });
    },

    find,

    findByIssue(repoOrigin, issueNumber, label) {
      return findByIssueOn(db, repoOrigin, issueNumber, label);
    },

    async list(filter = {}) {
      const limit = Math.min(Math.max(filter.limit ?? 100, 1), 1_000);
      if (!filter.statuses || filter.statuses.length === 0) {
        return await db.query<GithubIssueRunRow>("SELECT * FROM github_issue_runs ORDER BY created_at DESC LIMIT ?", [limit]);
      }
      const placeholders = filter.statuses.map(() => "?").join(", ");
      return await db.query<GithubIssueRunRow>(`SELECT * FROM github_issue_runs WHERE status IN (${placeholders})
         ORDER BY created_at DESC LIMIT ?`, [...filter.statuses, limit]);
    },

    async update(id, patch, now = Date.now()) {
      return await updateMatching(id, patch, now);
    },

    async updateIfStatus(id, expectedStatus, patch, now = Date.now()) {
      return await updateMatching(id, patch, now, expectedStatus);
    },

    async remove(id) {
      return (await db.exec("DELETE FROM github_issue_runs WHERE id = ?", [id])).changes > 0;
    },
  };
}

/** webhook の再送を弾く delivery 記録。 新規なら true。 */
export function makeGithubDeliveryLog(db: DbQueryable): {
  markProcessed(deliveryId: string, event: string, now?: number): Promise<boolean>;
  prune(olderThanMs: number, now?: number): Promise<number>;
} {
  return {
    async markProcessed(deliveryId, event, now = Date.now()) {
      const info = await db.exec(`INSERT INTO github_event_deliveries(delivery_id, event, received_at)
         VALUES (?, ?, ?) ON CONFLICT(delivery_id) DO NOTHING`, [deliveryId, event, now]);
      return info.changes > 0;
    },
    async prune(olderThanMs, now = Date.now()) {
      return (await db.exec("DELETE FROM github_event_deliveries WHERE received_at < ?", [now - olderThanMs])).changes;
    },
  };
}
