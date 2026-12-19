// delegation invoke の spawn と、その後 Lictor が独立に登録するセッションを
// 結びつけるための一時レジストリ（プロセス内メモリ）。
//
// 背景: `/co-spawn`（delegation）は wt.exe ターミナルを起動し、その中の Lictor が
// **別途** Concordia にセッション登録する（POST /v1/sessions）。spawn 時点では
// session_id が未確定なため、delegation テンプレの絵文字をセッションに直接焼けない。
// そこで spawn 時に (spawn_id, cwd, branch, emoji, call_name) を覚えておき、session.started
// 受信時に spawn_id で claim → セッション metadata/branch に焼く。cwd は旧 spawn の fallback。
// マッチは数秒以内に起きる
// 想定なので in-memory で十分（再起動で失っても既定アイコンに戻るだけ）。

import type { ConfluxSelection } from "../harness/reliability/conflux-policy.js";
import type { LaunchOrigin } from "../personal-contract/launch-origin.js";

const TTL_MS = 5 * 60 * 1000; // 5 分でexpire（取り違え防止）

export interface PendingDelegationSpawn {
  cwd: string;
  spawnId: string | null;
  /** Cc が spawn 前に解決した作業ブランチ。Session 登録時の照合・復元に使う。 */
  branch: string | null;
  emoji: string | null;
  callName: string;
  runId: string | null;
  /** 子会社由来の spawn なら子会社 id。 session.started 時に metadata.subsidiary_id へ焼く。 */
  subsidiaryId: string | null;
  /** project 限定 spawn ならプロジェクト名。 session.started 時に metadata.project へ焼く。 */
  project: string | null;
  /** Discord から起動した利用者。session surface 冒頭の mention / follow 案内に使う。 */
  requesterDiscordUserId: string | null;
  /** 新規 session に渡した初回 prompt。Discord session surface の冒頭にも写す。 */
  startupInjectText: string | null;
  /** 初回指示の全文ファイルが startupInjectText と異なるとき (委託)。 未着の再送はこの全文を送る。 */
  promptFilePath?: string;
  sourceDiscordGuildId: string | null;
  sourceDiscordChannelId: string | null;
  confluxSelection?: ConfluxSelection;
  confluxSlackChannelId?: string;
  /** Parent session that requested the delegation, when known. */
  parentSessionId: string | null;
  /** Whether goal-and-go remains enabled for the spawned session. */
  goalAndGo: boolean;
  /** Canonical team id selected before launch. */
  teamId: string | null;
  /** 起動前に確定した部署 id。 session.started で sessions.department_id へ焼く。 */
  departmentId: string | null;
  /**
   * spawn 時に選ばれた Memoria タスク。 session.started で current_task と
   * metadata へ焼き、 正常終了時の done 化 (end-session-flow) の根拠にする。
   */
  memoriaTaskId: number | null;
  memoriaTaskTitle: string | null;
  /** Discord TestWorkflow surface that requested this direct session spawn. */
  testSurfaceId: number | null;
  /**
   * 起動の起点 (spec/feature/personal-contract-auto-stop.md)。session.started で metadata.launch_origin へ焼き、
   * 質問待ちで切り離した委託を回答で再開するときに「元が self か」を確かめる。
   */
  launchOrigin?: LaunchOrigin;
  /**
   * 起動に使った本人の券 ID (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
   * session.started で metadata.owner_ticket_id へ焼き、launched_session_id を記録する。
   */
  ownerTicketId?: string | null;
  /**
   * 起動元の提案 ID (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
   * session.started で metadata.launch_proposal_id へ焼き、launched_session_id を紐付ける。
   */
  launchProposalId?: string | null;
  /**
   * 本人の入口種別 (例: "widget")。session.started で metadata.owner_entry へ焼く。
   */
  ownerEntry?: string | null;
  at: number;
}

const pending: PendingDelegationSpawn[] = [];

/** spawn 前後に呼ぶ。cwd が空なら記録しない（照合に使えないため）。 */
export function recordPendingDelegationSpawn(
  input: {
    cwd?: string | null;
    spawnId?: string | null;
    branch?: string | null;
    emoji?: string | null;
    callName: string;
    runId?: string | null;
    subsidiaryId?: string | null;
    project?: string | null;
    requesterDiscordUserId?: string | null;
    startupInjectText?: string | null;
    promptFilePath?: string | null;
    sourceDiscordGuildId?: string | null;
    sourceDiscordChannelId?: string | null;
    confluxSelection?: ConfluxSelection;
    confluxSlackChannelId?: string;
    parentSessionId?: string | null;
    goalAndGo?: boolean;
    teamId?: string | null;
    departmentId?: string | null;
    testSurfaceId?: number | null;
    memoriaTaskId?: number | null;
    memoriaTaskTitle?: string | null;
    launchOrigin?: LaunchOrigin;
    ownerTicketId?: string | null;
    launchProposalId?: string | null;
    ownerEntry?: string | null;
  },
  now = Date.now(),
): void {
  const cwd = (input.cwd ?? "").trim();
  if (!cwd) return;
  pending.push({
    cwd: normalize(cwd),
    spawnId: (input.spawnId ?? "").trim() || null,
    branch: (input.branch ?? "").trim() || null,
    emoji: (input.emoji ?? "").trim() || null,
    callName: input.callName,
    runId: (input.runId ?? "").trim() || null,
    subsidiaryId: (input.subsidiaryId ?? "").trim() || null,
    project: (input.project ?? "").trim() || null,
    requesterDiscordUserId: (input.requesterDiscordUserId ?? "").trim() || null,
    startupInjectText: (input.startupInjectText ?? "").trim() || null,
    ...(input.promptFilePath?.trim() ? { promptFilePath: input.promptFilePath.trim() } : {}),
    sourceDiscordGuildId: (input.sourceDiscordGuildId ?? "").trim() || null,
    sourceDiscordChannelId: (input.sourceDiscordChannelId ?? "").trim() || null,
    ...(input.confluxSelection ? { confluxSelection: input.confluxSelection } : {}),
    ...(input.confluxSlackChannelId ? { confluxSlackChannelId: input.confluxSlackChannelId } : {}),
    parentSessionId: (input.parentSessionId ?? "").trim() || null,
    goalAndGo: input.goalAndGo !== false,
    teamId: (input.teamId ?? "").trim() || null,
    departmentId: (input.departmentId ?? "").trim() || null,
    testSurfaceId:
      typeof input.testSurfaceId === "number" && Number.isInteger(input.testSurfaceId) && input.testSurfaceId > 0
        ? input.testSurfaceId
        : null,
    memoriaTaskId:
      typeof input.memoriaTaskId === "number" && Number.isInteger(input.memoriaTaskId) && input.memoriaTaskId > 0
        ? input.memoriaTaskId
        : null,
    memoriaTaskTitle: (input.memoriaTaskTitle ?? "").trim() || null,
    ...(input.launchOrigin ? { launchOrigin: input.launchOrigin } : {}),
    ...(input.ownerTicketId?.trim() ? { ownerTicketId: input.ownerTicketId.trim() } : {}),
    ...(input.launchProposalId?.trim() ? { launchProposalId: input.launchProposalId.trim() } : {}),
    ...(input.ownerEntry?.trim() ? { ownerEntry: input.ownerEntry.trim() } : {}),
    at: now,
  });
  prune(now);
}

/**
 * session.started で呼ぶ。repo_path に対応する pending spawn を 1 件 claim して返す。
 * マッチ規則: cwd 完全一致 → cwd が repo_path の祖先（AI が cwd 配下へ移動した場合）の順。
 * 同条件が複数あれば最新を採る。見つからなければ null。
 */
export function claimPendingDelegationSpawn(
  repoPath: string | null | undefined,
  now = Date.now(),
  spawnId?: string | null,
): PendingDelegationSpawn | null {
  prune(now);
  const sid = (spawnId ?? "").trim();
  if (sid) {
    const byId = pending.findIndex((item) => item.spawnId === sid);
    if (byId >= 0) return pending.splice(byId, 1)[0];
    return null;
  }
  const rp = normalize((repoPath ?? "").trim());
  if (!rp) return null;
  let bestIdx = -1;
  let bestScore = -1;
  for (let i = 0; i < pending.length; i++) {
    const p = pending[i];
    let score = -1;
    if (p.cwd === rp) score = 2;
    else if (rp.startsWith(`${p.cwd}/`)) score = 1;
    if (score < 0) continue;
    // 同スコアは最新（at 大）優先。スコア優先。
    if (score > bestScore || (score === bestScore && (bestIdx < 0 || p.at > pending[bestIdx].at))) {
      bestScore = score;
      bestIdx = i;
    }
  }
  if (bestIdx < 0) return null;
  const [claimed] = pending.splice(bestIdx, 1);
  return claimed;
}

export function forgetPendingDelegationSpawnByRunId(runId: string | null | undefined): void {
  const rid = (runId ?? "").trim();
  if (!rid) return;
  for (let i = pending.length - 1; i >= 0; i--) {
    if (pending[i].runId === rid) pending.splice(i, 1);
  }
}

export function forgetPendingDelegationSpawnBySpawnId(spawnId: string | null | undefined): void {
  const sid = (spawnId ?? "").trim();
  if (!sid) return;
  for (let i = pending.length - 1; i >= 0; i--) {
    if (pending[i].spawnId === sid) pending.splice(i, 1);
  }
}

/** パス区切りを `/` に正規化し末尾スラッシュを除去（Windows の `\` を吸収）。 */
function normalize(path: string): string {
  return path.replace(/\\/g, "/").replace(/\/+$/, "");
}

function prune(now: number): void {
  for (let i = pending.length - 1; i >= 0; i--) {
    if (now - pending[i].at > TTL_MS) pending.splice(i, 1);
  }
}

/** テスト用: レジストリを空にする。 */
export function _resetPendingDelegationSpawns(): void {
  pending.length = 0;
}
