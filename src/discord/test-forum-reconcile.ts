/**
 * Revisor の候補一覧と Test Forum の投稿を突き合わせる純粋な同期ロジック。
 * @implements spec/feature/revisor-test-forum-sync.md — Source and lifecycle
 */
import { createHash } from "node:crypto";
import type { DiscordTestSurfaceRow, DiscordTestSurfacesRepo } from "../db/discord-test-surfaces-repo.js";
import type {
  RevisorLocalPrDetail,
  RevisorOpenLocalPr,
} from "../pr/revisor-test-workflow-client.js";
import type { Awaitable } from "../shared/awaitable.js";

export interface TestForumCandidate {
  repoOrigin: string;
  prNumber: number;
  pullRequestId: string;
  title: string;
  url: string | null;
  headBranch: string;
  headSha: string;
  repoRootPath: string;
  worktreePath: string | null;
  /** Revisor の checkStatus (queued/running/test_ok/failed/action_required)。 */
  checkStatus: string;
  /** 提出元 Concordia セッション。 */
  sessionId: string | null;
  /** 提出セッションを操作していた Discord ユーザ (新規掲載時にメンションする)。 */
  mentionUserIds: readonly string[];
  /** Revisor local PR の詳細・判断事項。 取得失敗時は null (骨格情報だけで掲載する)。 */
  detail: RevisorLocalPrDetail | null;
  /** 描画元データの指紋。 一致する限り Discord へ編集を投げない。 */
  contentHash: string;
}

export interface TestForumSurfaceAdapter {
  postReviewReport?(surface: DiscordTestSurfaceRow, candidate: TestForumCandidate): Promise<void>;
  create(candidate: TestForumCandidate): Promise<{ threadId: string }>;
  /** 内容が変わった投稿を、 作り直さずスターターメッセージの編集でリフレッシュする。 */
  update(surface: DiscordTestSurfaceRow, candidate: TestForumCandidate): Promise<void>;
  /** DB id を customId に埋めるため、作成後に操作面を追加する。 */
  render?(surface: DiscordTestSurfaceRow): Promise<{ controlsMessageId: string }>;
  /** 表示済みの操作面を、その行の現在の状態で描き直す。 */
  refreshControls?(surface: DiscordTestSurfaceRow): Promise<void>;
  /** 審査状態が戻った候補から、既存の特権操作を取り外す。 */
  clearControls?(surface: DiscordTestSurfaceRow): Promise<void>;
  /** 審査の決着遷移をスレッドへ通常メッセージとして知らせる。 */
  postStatusChange(surface: DiscordTestSurfaceRow, candidate: TestForumCandidate): Promise<void>;
  /** 実際にマージされた PR を archive 前にスレッドへ記録する。 */
  postMerged(surface: DiscordTestSurfaceRow, terminal: TestForumTerminalPr): Promise<void>;
  close(surface: DiscordTestSurfaceRow, reason: TestSurfaceCloseReason): Promise<void>;
}

export interface TestForumTerminalPr {
  pullRequestId?: string;
  reviewReportVersion?: number;
  repoOrigin: string;
  prNumber: number;
  status: "merged" | "closed";
  mergeCommitSha: string | null;
}

/**
 * head-updated / worktree-removed は投稿を閉じる理由ではなくなった (編集で
 * リフレッシュする)。 型には旧 DB 行の close_reason として残る。
 */
export type TestSurfaceCloseReason =
  | "candidate-unavailable"
  | "merged"
  | "head-updated"
  | "spawn-target-updated";

/**
 * 投稿ごとのテスト・QA セッションのライフサイクル。 start は delegation run id を
 * 返す (起動失敗は null — 投稿の掲載自体は止めない)。 end は投稿を閉じるとき
 * (マージ・取り下げ・再審査落ち) に関連セッションを畳む。
 */
export interface TestForumQaHooks {
  start(candidate: TestForumCandidate, threadId: string): Promise<string | null>;
  end(surface: DiscordTestSurfaceRow): Promise<void>;
}

export interface TestForumReconcileResult {
  scanned: number;
  kept: number;
  updated: number;
  created: number;
  closed: number;
  /** Discord 操作に失敗して今周期は見送った投稿の数 (DB は書き戻さないので次周期で再試行)。 */
  failed: number;
}

/**
 * Revisor の open PR 一覧を候補へ写す。
 *
 * メンションはここでは解決しない。 掲載済みの投稿は `mentionUserIds` を読まないので、
 * 全候補ぶん先に引くと「新規掲載 0 件でも候補数ぶん session_events を走査する」
 * ことになる ([[2026-09-03-test-forum-reconcile-event-loop-stall]] Phase 2)。
 * 解決は新規掲載の直前に {@link reconcileTestForum} の `resolveMentions` で行う。
 */
export function buildTestForumCandidates(
  pullRequests: readonly RevisorOpenLocalPr[],
  mentions: ReadonlyMap<string, readonly string[]> = new Map(),
): TestForumCandidate[] {
  return pullRequests.map((pullRequest) => ({
    repoOrigin: pullRequest.repository,
    prNumber: pullRequest.number,
    pullRequestId: pullRequest.id,
    title: pullRequest.title,
    url: null,
    headBranch: pullRequest.headRef,
    headSha: pullRequest.headSha,
    repoRootPath: pullRequest.repositoryRootPath,
    worktreePath: null,
    checkStatus: pullRequest.checkStatus,
    sessionId: pullRequest.sessionId,
    mentionUserIds: (pullRequest.sessionId && mentions.get(pullRequest.sessionId)) || [],
    detail: pullRequest.detail,
    contentHash: contentHashOf(pullRequest),
  }));
}

/**
 * 描画に使うデータ全体の指紋。 描画関数は決定的なので、 これが一致する限り
 * 投稿の見た目も変わらない = Discord へ edit を投げない。
 */
function contentHashOf(pullRequest: RevisorOpenLocalPr): string {
  // メンションは新規掲載時の 1 回きりの挙動なので指紋に入れない。
  return createHash("sha256")
    .update(JSON.stringify({
      title: pullRequest.title,
      headSha: pullRequest.headSha,
      checkStatus: pullRequest.checkStatus,
      detail: pullRequest.detail,
    }))
    .digest("hex");
}

/** 審査の待機・開始・決着をスレッドへ知らせる。 */
function isAnnouncedStatus(checkStatus: string): boolean {
  return checkStatus === "queued" || checkStatus === "running" || checkStatus === "test_ok"
    || checkStatus === "failed"
    || checkStatus === "action_required";
}

function isAnnouncedTransition(previous: string | null, next: string): boolean {
  if (previous === next) return false;
  return isAnnouncedStatus(next);
}

function hasTestControls(candidate: TestForumCandidate): boolean {
  return candidate.checkStatus === "test_ok" && candidate.detail?.mergeable === true;
}

/**
 * 新規掲載の直前にだけメンションを解決した候補を返す。
 * resolver が無い / セッション紐づけが無い候補はそのまま (メンション無しで掲載)。
 */
async function withResolvedMentions(
  candidate: TestForumCandidate,
  resolvedMentions: Map<string, readonly string[]>,
  resolveMentions?: (sessionId: string) => Awaitable<readonly string[]>,
): Promise<TestForumCandidate> {
  if (!resolveMentions || !candidate.sessionId) return candidate;
  let mentionUserIds = resolvedMentions.get(candidate.sessionId);
  if (!mentionUserIds) {
    mentionUserIds = await resolveMentions(candidate.sessionId);
    resolvedMentions.set(candidate.sessionId, mentionUserIds);
  }
  return { ...candidate, mentionUserIds };
}

function prKey(origin: string, number: number): string {
  return `${origin.toLowerCase()}#${number}`;
}

function normalizedPath(value: string): string {
  return value.replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
}

function hasChangedSpawnTarget(
  surface: DiscordTestSurfaceRow,
  candidate: TestForumCandidate,
): boolean {
  return (
    !surface.repo_root_path
    || !surface.head_branch
    || normalizedPath(surface.repo_root_path) !== normalizedPath(candidate.repoRootPath)
    || surface.head_branch !== candidate.headBranch
  );
}

export async function reconcileTestForum(input: {
  candidates: readonly TestForumCandidate[];
  terminalPullRequests?: readonly TestForumTerminalPr[];
  getTerminalDetail?: (id: string) => Promise<RevisorLocalPrDetail>;
  surfaces: DiscordTestSurfacesRepo;
  adapter: TestForumSurfaceAdapter;
  qa?: TestForumQaHooks;
  /**
   * 新規掲載する候補の提出セッションから、 メンション対象を解決する。
   * 呼ばれるのは実際に投稿を作るときだけなので、 掲載済みばかりの周期では 1 度も走らない。
   * 省略時は候補が持つ `mentionUserIds` をそのまま使う。
   */
  resolveMentions?: (sessionId: string) => Awaitable<readonly string[]>;
  /**
   * 子会社の関連プロジェクトの範囲か。 範囲外になった PR (関連プロジェクトから外したもの) の投稿は、 終局の
   * 確認や報告を待たずにそのまま閉じる。 範囲外の PR の詳細を子会社へ載せないため報告は出さない
   * (2026-10-06、 GLab から Concordia を外した後もスレッドが開いたまま残った件)。 本社は省略 (全件が範囲)。
   */
  isInScope?: (repoOrigin: string) => boolean;
  log?: { warn(message: string): void };
}): Promise<TestForumReconcileResult> {
  const candidates = [...input.candidates];
  let backfillFailed = 0;
  const terminals = input.terminalPullRequests ?? [];
  // 記録済みの PR は照合の頭で 1 回だけ読んで Set にする。 終局 PR ごとに SQL を引くと
  // (終局 PR 数) × (scope 内の投稿数) で増え、 本社で 1 回 1.4〜1.7 秒止まっていた (FS-17)。
  // キーは candidatesByPr と同じ prKey で作る (SQL の lower() は ASCII しか畳まないので混ぜない)。
  // 照合中にこの Set が古くなることはない: 終局ループでは行を作らず、 同じ scope の照合は直列に走る。
  const recordedKeys = terminals.length > 0 && input.getTerminalDetail && input.surfaces.listRecordedPrKeys
    ? new Set((await input.surfaces.listRecordedPrKeys()).map((row) => prKey(row.repoOrigin, row.prNumber)))
    : null;
  const candidateKeys = new Set(candidates.map((candidate) => prKey(candidate.repoOrigin, candidate.prNumber)));
  // A quick review can merge between open-list polls. Only fetch new report-capable
  // terminal PRs, never all historic detailed PRs (the summary list stays small).
  for (const terminal of terminals) {
    const key = prKey(terminal.repoOrigin, terminal.prNumber);
    if (terminal.reviewReportVersion !== 1 || !terminal.pullRequestId || !input.getTerminalDetail
      || !recordedKeys || recordedKeys.has(key) || candidateKeys.has(key)) continue;
    try {
      const detail = await input.getTerminalDetail(terminal.pullRequestId);
      if (!detail.reviewReport) throw new Error("Terminal review history is unavailable");
      candidates.push({
        repoOrigin: terminal.repoOrigin, prNumber: terminal.prNumber,
        pullRequestId: terminal.pullRequestId, title: detail.title ?? `#${terminal.prNumber}`,
        url: null, headBranch: detail.headRef ?? "unknown", headSha: detail.headSha ?? detail.reviewReport.headSha,
        repoRootPath: "", worktreePath: null, checkStatus: terminal.status,
        sessionId: null, mentionUserIds: [], detail,
        contentHash: createHash("sha256").update(JSON.stringify(detail)).digest("hex"),
      });
      // 同じ PR が終局一覧に重複していても 2 度 backfill しない (旧 candidates.some と同じ)。
      candidateKeys.add(key);
    } catch (error) {
      backfillFailed++;
      input.log?.warn(`test-forum terminal report unavailable #${terminal.prNumber}: ${(error as Error).message}`);
    }
  }
  const candidatesByPr = new Map(candidates.map((candidate) => [
    prKey(candidate.repoOrigin, candidate.prNumber),
    candidate,
  ]));
  const terminalByPr = new Map((input.terminalPullRequests ?? []).map((pullRequest) => [
    prKey(pullRequest.repoOrigin, pullRequest.prNumber),
    pullRequest,
  ]));
  const existing = await input.surfaces.listOpen();
  const keptKeys = new Set<string>();
  let closed = 0;
  let updated = 0;
  let failed = backfillFailed;

  // 1 投稿の Discord 失敗 (archive / 権限 / rate limit) で同期全体を止めない。
  // 失敗した投稿は DB を書き戻さないので、 次周期に同じ処理をやり直す。
  const isolate = async (label: string, run: () => Promise<void>): Promise<void> => {
    try {
      await run();
    } catch (error) {
      failed += 1;
      input.log?.warn(`test-forum surface ${label} failed: ${(error as Error).message}`);
    }
  };

  /**
   * 新しい操作面を描く。 周期の始めに読んだ行ではなく描く直前の行を使い、描いている間に
   * マージ受付などで状態が進んだら、古い状態のボタンを残さず今の状態で描き直す。
   */
  const renderControls = async (surfaceId: number): Promise<void> => {
    if (!input.adapter.render) return;
    const current = await input.surfaces.findOpen(surfaceId);
    if (!current || current.controls_message_id) return;
    const renderedRunState = current.run_state;
    const rendered = await input.adapter.render(current);
    await input.surfaces.setControlsMessageId(surfaceId, rendered.controlsMessageId);
    const latest = await input.surfaces.findOpen(surfaceId);
    if (latest && latest.run_state !== renderedRunState && input.adapter.refreshControls) {
      await input.adapter.refreshControls(latest);
    }
  };

  for (const surface of existing) {
    const key = prKey(surface.repo_origin, surface.pr_number);
    const candidate = candidatesByPr.get(key);
    if (!candidate) {
      if (input.isInScope && !input.isInScope(surface.repo_origin)) {
        await isolate(key, async () => {
          await input.adapter.close(surface, "candidate-unavailable");
          if (input.qa) await input.qa.end(surface);
          await input.surfaces.close(surface.id, "candidate-unavailable");
          closed += 1;
        });
        continue;
      }
      if (input.getTerminalDetail && !terminalByPr.has(key)) {
        // An unavailable terminal list is not evidence that the report is complete.
        // Keep the thread until we can post its actual final state.
        continue;
      }
      // マージ・取り下げ・再審査落ちで候補から消えた。 投稿を閉じ、 関連する
      // テスト・QA セッションも一緒に終わらせる (end-session で先に閉じていれば no-op)。
      await isolate(key, async () => {
        const terminal = terminalByPr.get(key);
        if (terminal?.pullRequestId && input.getTerminalDetail && input.adapter.postReviewReport) {
          // Fetch only this closing surface, not the full terminal PR archive. A failed
          // detail/delivery read must leave it open so the final report can be retried.
          const detail = await input.getTerminalDetail(terminal.pullRequestId);
          await input.adapter.postReviewReport(surface, {
            repoOrigin: surface.repo_origin, prNumber: surface.pr_number,
            pullRequestId: terminal.pullRequestId, title: detail.title ?? `#${surface.pr_number}`,
            url: null, headBranch: detail.headRef ?? surface.head_branch ?? "unknown",
            headSha: detail.headSha ?? detail.reviewReport?.headSha ?? surface.head_sha,
            repoRootPath: surface.repo_root_path ?? "", worktreePath: surface.worktree_path,
            checkStatus: detail.checkStatus ?? terminal.status, sessionId: null,
            mentionUserIds: [], detail, contentHash: "terminal",
          });
        }
        const closeReason = terminal?.status === "merged" ? "merged" : "candidate-unavailable";
        // archive 後は通常メッセージを送れない。終局通知を先に残してから閉じる。
        if (terminal?.status === "merged") await input.adapter.postMerged(surface, terminal);
        await input.adapter.close(surface, closeReason);
        if (input.qa) await input.qa.end(surface);
        await input.surfaces.close(surface.id, closeReason);
        closed += 1;
      });
      continue;
    }
    if (hasChangedSpawnTarget(surface, candidate)) {
      await isolate(key, async () => {
        await input.adapter.close(surface, "spawn-target-updated");
        if (input.qa) await input.qa.end(surface);
        await input.surfaces.close(surface.id, "spawn-target-updated");
        closed += 1;
      });
      continue;
    }
    // 更新に失敗しても投稿は生きている扱いにする (kept に入れないと下の作成ループが
    // 同じ PR の投稿を二重に立ててしまう)。
    keptKeys.add(key);
    // 操作面は Test OK かつ mergeable の間だけ許可する。既に表示したボタンを残すと、
    // 審査が失効した後にも特権 spawn / merge を誘導してしまう。
    if (surface.controls_message_id && !hasTestControls(candidate) && input.adapter.clearControls) {
      await isolate(`${key}:clear-controls`, async () => {
        await input.adapter.clearControls!(surface);
        await input.surfaces.clearControlsMessageId(surface.id);
      });
    }
    // 操作面の導入前に立った投稿 (controls_message_id 未設定) には、 head が変わるまで
    // 操作が一切出ない。 保持する候補にも遅れて操作面を足す。 マージ受付中の行は
    // 描く直前の状態で描くのでボタンは出ない。
    if (!surface.controls_message_id && hasTestControls(candidate) && input.adapter.render) {
      await isolate(`${key}:controls`, () => renderControls(surface.id));
    }
    if (surface.content_hash !== candidate.contentHash) {
      // head 前進や判断事項の変化は投稿の作り直しではなく編集で反映する。
      await isolate(key, async () => {
        await input.adapter.update(surface, candidate);
        await input.adapter.postReviewReport?.(surface, candidate);
        if (isAnnouncedTransition(surface.check_status, candidate.checkStatus)) {
          // 通知に添えるマージボタンは、送る直前の受付状態で出し分ける。
          await input.adapter.postStatusChange(await input.surfaces.findOpen(surface.id) ?? surface, candidate);
        }
        await input.surfaces.updateContent(surface.id, {
          headSha: candidate.headSha,
          contentHash: candidate.contentHash,
          checkStatus: candidate.checkStatus,
        });
        updated += 1;
      });
    }
  }

  let created = 0;
  // 同じ提出セッションから複数 PR が新規掲載されても、重い event 走査は周期内で 1 回に畳む。
  const resolvedMentions = new Map<string, readonly string[]>();
  for (const candidate of candidates) {
    const key = prKey(candidate.repoOrigin, candidate.prNumber);
    if (keptKeys.has(key)) continue;
    await isolate(key, async () => {
      const posted = await withResolvedMentions(candidate, resolvedMentions, input.resolveMentions);
      const createdSurface = await input.adapter.create(posted);
      const row = await input.surfaces.create({
        repoOrigin: candidate.repoOrigin,
        prNumber: candidate.prNumber,
        headSha: candidate.headSha,
        repoRootPath: candidate.repoRootPath,
        headBranch: candidate.headBranch,
        worktreePath: candidate.worktreePath,
        threadId: createdSurface.threadId,
        // 決着済み候補を初めて見た周期でも通常の状態投稿を出す。投稿に失敗した
        // 場合は null のまま残し、次周期の update 経路で同じ投稿を再試行する。
        contentHash: null,
        checkStatus: null,
      });
      created += 1;
      await input.adapter.postReviewReport?.(row, posted);
      if (isAnnouncedStatus(posted.checkStatus)) {
        await input.adapter.postStatusChange(row, posted);
      }
      await input.surfaces.updateContent(row.id, {
        headSha: candidate.headSha,
        contentHash: candidate.contentHash,
        checkStatus: candidate.checkStatus,
      });
      // テスト・QA セッションの起動点は明示的な「テスト開始」ボタン。
      // 掲載は登録時点 (審査前) に起きるので、 ここでは自動起動しない。
      // 操作面 (テスト開始/マージ) は Test OK かつ mergeable な候補だけに付ける。
      // 失敗しても投稿は残り、 次周期の backfill が操作面を貼り直す。
      if (hasTestControls(posted) && input.adapter.render) {
        await isolate(`${key}:controls`, () => renderControls(row.id));
      }
    });
  }

  return { scanned: existing.length, kept: keptKeys.size, updated, created, closed, failed };
}
