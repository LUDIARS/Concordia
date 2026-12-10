import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export type DiscordTestSurfaceStatus = "open" | "closed";

export interface DiscordTestSurfaceRow {
  id: number;
  scope: string;
  repo_origin: string;
  pr_number: number;
  head_sha: string;
  repo_root_path: string | null;
  head_branch: string | null;
  worktree_path: string | null;
  thread_id: string;
  status: DiscordTestSurfaceStatus;
  created_at: number;
  closed_at: number | null;
  close_reason: string | null;
  /** 投稿の描画元データの指紋。 変わったときだけ Discord の投稿を編集する。 */
  content_hash: string | null;
  /** 投稿と一緒に起動したテスト・QA delegation run。 投稿を閉じるとき session も畳む。 */
  qa_run_id: string | null;
  /** merging はマージ受付後、Revisor の結果が確定するまで (結果不明のままなら確定まで保持)。 */
  run_state: "candidate" | "starting" | "testing" | "merging" | "merged";
  provider: "codex" | "claude";
  model: string;
  effort: "minimal" | "low" | "medium" | "high" | "xhigh";
  session_id: string | null;
  local_pr_id: string | null;
  controls_message_id: string | null;
  /** 前回同期時の Revisor checkStatus。 審査の決着遷移の検知に使う。 */
  check_status: string | null;
}

export interface DiscordTestSurfacesRepo {
  /**
   * scope 内で投稿を作ったことのある PR (閉じた投稿も含む)。 短い審査で終局した PR の backfill を 1 回に限るため。
   * 照合は終局 PR ごとに 1 件ずつ SQL を引いていた (本社で 1 回 1.4〜1.7 秒の停止、 FS-17) ので、
   * 1 回で全件を返し呼び出し側で Set にする。 正規化 (大小文字) は呼び出し側の prKey に揃えるため生の値を返す。
   */
  listRecordedPrKeys?(): Promise<Array<{ repoOrigin: string; prNumber: number }>>;
  listOpen(): Promise<DiscordTestSurfaceRow[]>;
  /** 閉じたスレッド (一括削除の対象、 test-forum-purge.ts)。 */
  listClosed(): Promise<DiscordTestSurfaceRow[]>;
  findOpen(id: number): Promise<DiscordTestSurfaceRow | null>;
  create(input: {
    repoOrigin: string;
    prNumber: number;
    headSha: string;
    repoRootPath: string;
    headBranch: string;
    worktreePath: string | null;
    threadId: string;
    contentHash: string | null;
    checkStatus: string | null;
  }): Promise<DiscordTestSurfaceRow>;
  /** 編集リフレッシュ後の head/指紋の書き戻し。 行は作り直さない (thread は同じ)。 */
  updateContent(id: number, input: { headSha: string; contentHash: string | null; checkStatus: string | null }): Promise<void>;
  setQaRun(id: number, qaRunId: string): Promise<void>;
  close(id: number, reason: string): Promise<void>;
  updateRunConfig(id: number, config: { provider: "codex" | "claude"; model: string; effort: DiscordTestSurfaceRow["effort"] }): Promise<void>;
  /** candidate を原子的に起動予約へ進める。 false は別要求が先に予約済み。 */
  markStarting(id: number): Promise<boolean>;
  /** 同期 spawn 要求が失敗した場合だけ candidate へ戻す。 */
  resetStarting(id: number): Promise<void>;
  markTesting(id: number, sessionId: string, worktreePath?: string | null): Promise<void>;
  setLocalPrId(id: number, localPrId: string): Promise<void>;
  /**
   * Test OK の candidate / testing を原子的にマージ受付へ進める。 false は受付済み・
   * マージ済み・状態変化のいずれかで、Revisor へマージを要求してはならない。
   */
  claimMerge(id: number): Promise<boolean>;
  /**
   * Revisor がマージを実行していないと根拠を持って言える場合 (要求前の失敗・認可拒否・
   * 既知の拒否) だけ、受付をテスト起動状況に応じた状態へ戻す。 結果不明では呼ばない。
   */
  releaseMerge(id: number): Promise<void>;
  /** Revisor でマージを確認した候補を merged にする。 */
  markMerged(id: number): Promise<void>;
  setControlsMessageId(id: number, messageId: string): Promise<void>;
  /** 操作を許可しない候補から、表示済みの操作面を取り外す。 */
  clearControlsMessageId(id: number): Promise<void>;
}

export function makeDiscordTestSurfacesRepo(
  db: DbQueryable,
  scope = "",
  nowSec: () => number = () => Math.floor(Date.now() / 1000),
): DiscordTestSurfacesRepo {
  return {
    async listRecordedPrKeys() {
      return await db.query<{ repoOrigin: string; prNumber: number }>(`SELECT DISTINCT repo_origin AS "repoOrigin", pr_number AS "prNumber"
        FROM discord_test_surfaces WHERE scope = ?`, [scope]);
    },
    async listOpen() {
      return await db.query<DiscordTestSurfaceRow>(`SELECT * FROM discord_test_surfaces
         WHERE scope = ? AND status = 'open'
         ORDER BY created_at, id`, [scope]);
    },
    async listClosed() {
      return await db.query<DiscordTestSurfaceRow>(`SELECT * FROM discord_test_surfaces
         WHERE scope = ? AND status = 'closed'
         ORDER BY created_at, id`, [scope]);
    },
    async findOpen(id) {
      return await queryOne<DiscordTestSurfaceRow>(db, `SELECT * FROM discord_test_surfaces WHERE id = ? AND scope = ? AND status = 'open'`, [id, scope]);
    },
    async create(input) {
      const row = await queryOne<DiscordTestSurfaceRow>(db,
        `INSERT INTO discord_test_surfaces
           (scope, repo_origin, pr_number, head_sha, repo_root_path, head_branch,
            worktree_path, thread_id, status, created_at, content_hash, check_status)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'open', ?, ?, ?)
         RETURNING *`,
        [
          scope,
          input.repoOrigin,
          input.prNumber,
          input.headSha,
          input.repoRootPath,
          input.headBranch,
          input.worktreePath,
          input.threadId,
          nowSec(),
          input.contentHash,
          input.checkStatus,
        ],
      );
      if (!row) throw new Error("discord_test_surfaces insert returned no row");
      return row;
    },
    async updateContent(id, input) {
      await db.exec(`UPDATE discord_test_surfaces
         SET head_sha = ?, content_hash = ?, check_status = ?
         WHERE id = ? AND scope = ? AND status = 'open'`, [input.headSha, input.contentHash, input.checkStatus, id, scope]);
    },
    async setQaRun(id, qaRunId) {
      await db.exec(`UPDATE discord_test_surfaces
         SET qa_run_id = ?
         WHERE id = ? AND scope = ?`, [qaRunId, id, scope]);
    },
    async close(id, reason) {
      await db.exec(`UPDATE discord_test_surfaces
         SET status = 'closed', closed_at = ?, close_reason = ?
         WHERE id = ? AND scope = ? AND status = 'open'`, [nowSec(), reason, id, scope]);
    },
    async updateRunConfig(id, config) {
      await db.exec(`UPDATE discord_test_surfaces SET provider = ?, model = ?, effort = ?
         WHERE id = ? AND scope = ? AND status = 'open' AND run_state = 'candidate'`, [config.provider, config.model, config.effort, id, scope]);
    },
    async markStarting(id) {
      const result = await db.exec(`UPDATE discord_test_surfaces SET run_state = 'starting'
         WHERE id = ? AND scope = ? AND status = 'open' AND run_state = 'candidate'`, [id, scope]);
      return result.changes === 1;
    },
    async resetStarting(id) {
      await db.exec(`UPDATE discord_test_surfaces SET run_state = 'candidate'
         WHERE id = ? AND scope = ? AND status = 'open'
           AND run_state = 'starting' AND session_id IS NULL`, [id, scope]);
    },
    async markTesting(id, sessionId, worktreePath = null) {
      await db.exec(`UPDATE discord_test_surfaces
         SET run_state = 'testing', session_id = ?, worktree_path = COALESCE(?, worktree_path)
         WHERE id = ? AND scope = ? AND status = 'open'
           AND run_state IN ('candidate', 'starting')`, [sessionId, worktreePath, id, scope]);
    },
    async setLocalPrId(id, localPrId) {
      await db.exec(`UPDATE discord_test_surfaces SET local_pr_id = ? WHERE id = ? AND scope = ? AND status = 'open'`, [localPrId, id, scope]);
    },
    async claimMerge(id) {
      const result = await db.exec(`UPDATE discord_test_surfaces SET run_state = 'merging'
         WHERE id = ? AND scope = ? AND status = 'open'
           AND check_status = 'test_ok' AND run_state IN ('candidate', 'testing')`, [id, scope]);
      return result.changes === 1;
    },
    async releaseMerge(id) {
      await db.exec(`UPDATE discord_test_surfaces
         SET run_state = CASE WHEN session_id IS NULL THEN 'candidate' ELSE 'testing' END
         WHERE id = ? AND scope = ? AND status = 'open' AND run_state = 'merging'`, [id, scope]);
    },
    async markMerged(id) {
      await db.exec(`UPDATE discord_test_surfaces SET run_state = 'merged'
         WHERE id = ? AND scope = ? AND status = 'open'
           AND run_state IN ('candidate', 'testing', 'merging')`, [id, scope]);
    },
    async setControlsMessageId(id, messageId) {
      await db.exec(`UPDATE discord_test_surfaces SET controls_message_id = ? WHERE id = ? AND scope = ?`, [messageId, id, scope]);
    },
    async clearControlsMessageId(id) {
      await db.exec(`UPDATE discord_test_surfaces SET controls_message_id = NULL WHERE id = ? AND scope = ?`, [id, scope]);
    },
  };
}
