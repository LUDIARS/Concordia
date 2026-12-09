/**
 * リポ担当エージェントへの受け渡しのユースケース。
 *
 * - onGateDenied: ゲートの deny (cwd と作業先のずれ) を契機に requested 行を書き、
 *   deny 応答へ依頼文の書き方 (同じ checkout なら §3.5 の案内) を返す。
 * - onAssistantText: 親の発言の repo-brief を受け取り、 担当を立てる / 担当へ追加依頼を渡す。
 * - onChildRegistered / onSessionEnded: 子の登録・終了で親子の状態を結ぶ。
 * - sweep: 時間切れ・保留中の spawn・副契機 (リポ分岐) を監視の走査ごとに処理する。
 *
 * 状態は親 metadata の行 (repo-agents-state) で持ち、 更新は updateMetadata の中で
 * 現在値に対して遷移させる (読んでから書く間に別経路が更新しても遷移規則が守られる)。
 *
 * @implements spec/feature/session-auto-succession.md §3.3, §3.4, §3.5 (CC-AUTO-SUCC-02, INV-1, INV-3, INV-5, INV-7)
 */

import type { SessionRow } from "../../shared/types.js";
import type { PendingRepoAgentLink } from "../pending-relictor.js";
import type { SpawnProvider, SpawnRequest, SpawnResult } from "../spawner.js";
import { isDelegatedSession, isRepoAgentSession, parseSessionMetadata } from "./managed-session.js";
import {
  branchedCheckouts,
  decideRepoAgentHandoff,
  isRepoMismatchDenial,
  launchCheckoutOf,
  resolveCheckout,
  type GateHitLike,
  type ResolvedCheckout,
} from "./repo-agent-policy.js";
import {
  buildAlreadyAssignedText,
  buildAssignedNoticeText,
  buildAssignmentLine,
  buildBranchBriefRequestText,
  buildBriefRequestText,
  buildChildBriefText,
  buildChildEndedNoticeText,
  buildChildFollowupText,
  buildChildTitle,
  buildChildWaitingNoticeText,
  buildRejectedBriefText,
  hasRepoBriefFence,
  parseRepoBriefs,
  type RepoBrief,
} from "./repo-brief.js";
import {
  addRequestedRow,
  expiredRepoAgents,
  findRepoAgent,
  isLiveRepoAgent,
  patchRepoAgent,
  readRepoAgentOf,
  readRepoAgents,
  REPO_AGENTS_METADATA_KEY,
  transitionRepoAgent,
  type RepoAgentRow,
  type RepoAgentTrigger,
  type RowsResult,
} from "./repo-agents-state.js";
import {
  decideChildReport,
  readLastReportedKey,
  REPO_AGENT_REPORT_METADATA_KEY,
  reportKeyOf,
  reportMetadata,
  type AssistantFrame,
} from "./repo-agent-report.js";
import type { RepoAgentSettings } from "./succession-settings.js";
import type { SpawnBudget } from "./spawn-budget.js";
import type { Awaitable } from "../../shared/awaitable.js";

export const REPO_AGENT_INJECT_SOURCE = "auto:repo-agent";
export const REPO_AGENT_BRIEF_INJECT_SOURCE = "auto:repo-agent-brief";
/** pending succession の TTL と同じ。 これを過ぎた spawning 行は子が来ない (§8)。 */
export const REPO_AGENT_SPAWNING_TIMEOUT_SEC = 5 * 60;

export interface RepoAgentServicePorts {
  sessions: {
    findSession(id: string): Awaitable<SessionRow | null>;
    updateMetadata(id: string, update: (current: Record<string, unknown>) => Record<string, unknown>): void | Promise<void>;
  };
  settings(): RepoAgentSettings;
  registeredRepos(): readonly string[];
  workspaceRoots(): readonly string[];
  projectCodeFor(repo: string): string | null;
  toSpawnProvider(provider: string): SpawnProvider | null;
  isSessionEnding(metadataJson: string | null): boolean;
  inject(sessionId: string, text: string, source: string): void | Promise<void>;
  /** 親スレッドへの 1 行投稿 (best-effort)。 */
  postLine(sessionId: string, text: string): Promise<void>;
  /** 子のスレッド表記 (Discord チャンネル mention 等)。 未作成なら null。 */
  childThread(childSessionId: string): Promise<string | null>;
  /** 子の最後の assistant 発言と時刻 (終了通知の抜粋と、 待機報告の鍵に使う)。 */
  lastAssistantFrame(sessionId: string): Awaitable<AssistantFrame | null>;
  /** 人間 (親) の返事を待っているか (awaiting-human と同じ判定)。 */
  isAwaitingHuman(session: SessionRow): Promise<boolean>;
  recordPending(input: { cwd: string; spawnId: string; handoff: string; repoAgent: PendingRepoAgentLink }): void;
  forgetPending(spawnId: string): void;
  spawn(request: SpawnRequest): Promise<SpawnResult>;
  spawnBudget: SpawnBudget;
  newSpawnId(): string;
  now(): number;
  log: { info(message: string): void; warn(message: string): void };
}

export interface GateDeniedInput {
  sessionId: string;
  hits: readonly GateHitLike[];
  cwd: string | null;
  filePath: string | null;
}

export interface RepoAgentService {
  /** deny 応答に載せる案内。 契機でなければ null。 */
  onGateDenied(input: GateDeniedInput): Awaitable<string | null>;
  onAssistantText(sessionId: string, text: string): Promise<void>;
  /** 手動 (02c): POST /v1/sessions/:id/repo-agents。 */
  submitBriefs(sessionId: string, text: string): Promise<{ accepted: number; rejected: number }>;
  onChildRegistered(link: PendingRepoAgentLink, childSessionId: string): Promise<void>;
  onSessionEnded(sessionId: string): Promise<void>;
  sweep(session: SessionRow, idle: boolean): Promise<void>;
  list(sessionId: string): Awaitable<RepoAgentRow[]>;
}

function pathOfAction(cwd: string | null, filePath: string | null): string | null {
  // filePath の方が具体的 (cwd は起動 cwd のまま別リポのファイルを編集していることがある)。
  if (filePath && /^(?:[A-Za-z]:[\\/]|\/)/.test(filePath)) return filePath;
  return cwd && cwd.trim() ? cwd : null;
}

export function createRepoAgentService(ports: RepoAgentServicePorts): RepoAgentService {
  /** 親の行を現在値に対して更新する。 結果 (成否) を返す。 */
  const updateRows = async (
    parentId: string,
    change: (rows: RepoAgentRow[]) => RowsResult,
  ): Promise<RowsResult> => {
    let result: RowsResult = { ok: false, reason: "not_found" };
    // update は書き込みトランザクションの中で後から呼ばれる。 result を読むのは await の後。
    await ports.sessions.updateMetadata(parentId, (current) => {
      result = change(readRepoAgents(current));
      return result.ok ? { ...current, [REPO_AGENTS_METADATA_KEY]: result.rows } : current;
    });
    return result;
  };

  const rowsOf = (session: SessionRow): RepoAgentRow[] => readRepoAgents(parseSessionMetadata(session.metadata));

  const decide = (parent: SessionRow, target: ResolvedCheckout | null) => {
    const metadata = parseSessionMetadata(parent.metadata);
    return decideRepoAgentHandoff({
      parentStatus: parent.status,
      spawnable: ports.toSpawnProvider(parent.provider) !== null,
      managedElsewhere: isRepoAgentSession(metadata) || isDelegatedSession(metadata),
      launchCheckout: launchCheckoutOf(parent.repo_path, ports.registeredRepos()),
      target,
      agents: readRepoAgents(metadata),
      sessionEnding: ports.isSessionEnding(parent.metadata),
    }, ports.settings());
  };

  const request = async (
    parent: SessionRow,
    target: ResolvedCheckout,
    trigger: RepoAgentTrigger,
    rule: string | null,
  ): Promise<RowsResult> => updateRows(parent.id, (rows) => addRequestedRow(rows, {
    checkout: target.checkout,
    project_code: ports.projectCodeFor(target.repo),
    trigger,
    rule,
    now: ports.now(),
  }));

  const spawnFromRow = async (parent: SessionRow, row: RepoAgentRow, brief: string): Promise<void> => {
    const provider = ports.toSpawnProvider(parent.provider);
    if (!provider) return;
    if (!ports.spawnBudget.tryTake()) {
      // 上限超過は requested のまま依頼文を保留し、 次の走査で立てる (§3.2)。
      await updateRows(parent.id, (rows) => patchRepoAgent(rows, row.checkout, { pending_brief: brief }));
      ports.log.info(`repo-agent: spawn 上限のため保留 parent=${parent.id} checkout=${row.checkout}`);
      return;
    }
    const spawnId = ports.newSpawnId();
    const moved = await updateRows(parent.id, (rows) => transitionRepoAgent(rows, row.checkout, "spawning", ports.now(),
      { spawn_id: spawnId, pending_brief: null }));
    if (!moved.ok) {
      ports.log.warn(`repo-agent: spawning へ遷移できません parent=${parent.id} checkout=${row.checkout}: ${moved.reason}`);
      return;
    }
    const link: PendingRepoAgentLink = { parentSessionId: parent.id, checkout: row.checkout, projectCode: row.project_code };
    ports.recordPending({
      cwd: row.checkout,
      spawnId,
      handoff: buildChildBriefText({ parentSessionId: parent.id, checkout: row.checkout, projectCode: row.project_code, brief }),
      repoAgent: link,
    });
    // INV-7: 担当は親と同じ provider で立てる。
    // リポ担当は親セッションの停止・分岐を引き金に Cc が立てる (連鎖 = self-automation)。個人契約では起動しない。
    const result = await ports.spawn({
      provider, origin: "self-automation", cwd: row.checkout, mode: "tab", title: buildChildTitle(row.project_code, brief), spawnId,
    });
    if (result.ok) {
      ports.log.info(`repo-agent: spawned parent=${parent.id} checkout=${row.checkout}`);
      return;
    }
    ports.forgetPending(spawnId);
    await updateRows(parent.id, (rows) => transitionRepoAgent(rows, row.checkout, "spawn_failed", ports.now(),
      { note: result.error.slice(0, 300) }));
    await ports.inject(parent.id, `【リポ担当を立てられませんでした】${row.checkout}: ${result.error}`, REPO_AGENT_INJECT_SOURCE);
  };

  const acceptBrief = async (parent: SessionRow, brief: RepoBrief): Promise<boolean> => {
    const existing = findRepoAgent(rowsOf(parent), brief.target.checkout);
    if (existing && existing.status === "active" && existing.child_session_id) {
      // §3.5: 担当がいる checkout への repo-brief は追加依頼として子へ渡す。
      await ports.inject(existing.child_session_id, buildChildFollowupText(parent.id, brief.brief), REPO_AGENT_BRIEF_INJECT_SOURCE);
      return true;
    }
    if (existing && existing.status === "spawning") {
      await ports.inject(parent.id, buildAlreadyAssignedText(existing.checkout, null), REPO_AGENT_INJECT_SOURCE);
      return false;
    }
    if (existing && existing.status === "requested") {
      await spawnFromRow(parent, existing, brief.brief);
      return true;
    }
    // requested 行と一致しない = 手動 (02c)。
    const decision = decide(parent, brief.target);
    if (decision.action === "skip") {
      ports.log.info(`repo-agent: 手動依頼を見送り parent=${parent.id} checkout=${brief.target.checkout} reason=${decision.reason}`);
      if (decision.reason === "agent_limit") {
        await ports.inject(parent.id, `【リポ担当の上限】担当は ${ports.settings().maxAgentsPerParent} までです。${brief.target.checkout} は立てませんでした。`, REPO_AGENT_INJECT_SOURCE);
      }
      return false;
    }
    const requested = await request(parent, decision.target, "manual", null);
    if (!requested.ok) return false;
    await spawnFromRow(parent, requested.row, brief.brief);
    return true;
  };

  const submitBriefs = async (sessionId: string, text: string): Promise<{ accepted: number; rejected: number }> => {
    const parent = await ports.sessions.findSession(sessionId);
    if (!parent || parent.status !== "active" || !ports.settings().enabled) return { accepted: 0, rejected: 0 };
    const parsed = parseRepoBriefs(text, (path) => resolveCheckout(path, ports.registeredRepos()));
    if (parsed.rejected.length > 0) await ports.inject(sessionId, buildRejectedBriefText(parsed.rejected), REPO_AGENT_INJECT_SOURCE);
    let accepted = 0;
    for (const brief of parsed.briefs) {
      if (await acceptBrief(parent, brief)) accepted++;
    }
    return { accepted, rejected: parsed.rejected.length };
  };

  const expire = async (parent: SessionRow): Promise<void> => {
    const settings = ports.settings();
    const expired = expiredRepoAgents(rowsOf(parent), ports.now(), {
      briefTimeoutSec: settings.briefTimeoutSec, spawningTimeoutSec: REPO_AGENT_SPAWNING_TIMEOUT_SEC,
    });
    for (const item of expired) {
      const note = item.to === "brief_missing" ? "brief timeout" : "child did not register (pending expired)";
      const moved = await updateRows(parent.id, (rows) => transitionRepoAgent(rows, item.checkout, item.to, ports.now(), { note }));
      if (moved.ok) ports.log.info(`repo-agent: ${item.checkout} → ${item.to} parent=${parent.id}`);
    }
  };

  const retryPending = async (parent: SessionRow): Promise<void> => {
    for (const row of rowsOf(parent)) {
      if (row.status !== "requested" || !row.pending_brief) continue;
      await spawnFromRow(parent, row, row.pending_brief);
    }
  };

  /** §3.4 の 5: 子 (リポ担当) が判断待ち・完了境界で待機に入ったら、 その発言を親へ 1 回だけ届ける。 */
  const reportChildWaiting = async (child: SessionRow, idle: boolean): Promise<void> => {
    const metadata = parseSessionMetadata(child.metadata);
    const of = readRepoAgentOf(metadata);
    if (!of) return;
    const parent = await ports.sessions.findSession(of.parent_session_id);
    // 完了境界の最終回答が ask マーカーのこともあるので、 待機中でも判断待ちかを確かめて見出しを決める。
    const decision = decideChildReport({
      childActive: child.status === "active",
      parentActive: parent?.status === "active",
      idle,
      awaitingHuman: await ports.isAwaitingHuman(child),
      lastFrame: await ports.lastAssistantFrame(child.id),
      lastReportedKey: readLastReportedKey(metadata),
    });
    if (decision.action !== "report" || !parent) return;
    // 記録先行 (INV-1): 鍵を書けたときだけ送る。 別経路が先に同じ鍵を書いていれば送らない。
    let claimed = false;
    await ports.sessions.updateMetadata(child.id, (current) => {
      if (readLastReportedKey(current) === decision.key) return current;
      claimed = true;
      return { ...current, [REPO_AGENT_REPORT_METADATA_KEY]: reportMetadata(decision.key, decision.kind, ports.now()) };
    });
    if (!claimed) return;
    await ports.inject(parent.id, buildChildWaitingNoticeText({
      childSessionId: child.id, checkout: of.checkout, kind: decision.kind, message: decision.text,
    }), REPO_AGENT_INJECT_SOURCE);
    ports.log.info(`repo-agent: 子の ${decision.kind} を親へ報告 parent=${parent.id} child=${child.id}`);
  };

  const proposeBranches = async (parent: SessionRow): Promise<void> => {
    const candidates = branchedCheckouts({
      launchCheckout: launchCheckoutOf(parent.repo_path, ports.registeredRepos()),
      activeRepos: parseActiveRepos(parent.active_repos),
      registeredRepos: ports.registeredRepos(),
      workspaceRoots: ports.workspaceRoots(),
    });
    const requested: string[] = [];
    for (const target of candidates) {
      // 行を書くたびに親を読み直す: 直前の行が上限・重複の判定に効くように。
      const latest = await ports.sessions.findSession(parent.id);
      if (!latest) return;
      if (findRepoAgent(rowsOf(latest), target.checkout)) continue; // 一度提案した checkout は重ねない (INV-1)
      if (decide(latest, target).action !== "assign") continue;
      if ((await request(latest, target, "branch", null)).ok) requested.push(target.checkout);
    }
    if (requested.length > 0) await ports.inject(parent.id, buildBranchBriefRequestText(requested), REPO_AGENT_INJECT_SOURCE);
  };

  return {
    async onGateDenied(input) {
      if (!ports.settings().enabled) return null;
      const hit = input.hits.find(isRepoMismatchDenial);
      if (!hit) return null;
      const parent = await ports.sessions.findSession(input.sessionId);
      const path = pathOfAction(input.cwd, input.filePath);
      if (!parent || !path) return null;
      const target = resolveCheckout(path, ports.registeredRepos());
      const decision = decide(parent, target);
      if (decision.action === "skip") {
        if (decision.reason !== "already_assigned" || !target) return null;
        const row = findRepoAgent(rowsOf(parent), target.checkout);
        return buildAlreadyAssignedText(target.checkout, row?.child_session_id ?? null);
      }
      // 記録先行 (INV-1): 案内を返す前に requested 行を書く。
      const requested = await request(parent, decision.target, "gate", hit.rule);
      if (!requested.ok) return null;
      ports.log.info(`repo-agent: gate deny を契機に requested parent=${parent.id} checkout=${decision.target.checkout} rule=${hit.rule}`);
      return buildBriefRequestText(decision.target.checkout);
    },

    async onAssistantText(sessionId, text) {
      if (!hasRepoBriefFence(text)) return;
      await submitBriefs(sessionId, text);
    },

    submitBriefs,

    async onChildRegistered(link, childSessionId) {
      const moved = await updateRows(link.parentSessionId, (rows) =>
        transitionRepoAgent(rows, link.checkout, "active", ports.now(), { child_session_id: childSessionId }));
      if (!moved.ok) {
        ports.log.warn(`repo-agent: 子の登録を親へ結べません parent=${link.parentSessionId} child=${childSessionId}: ${moved.reason}`);
        return;
      }
      const thread = await ports.childThread(childSessionId);
      await ports.inject(link.parentSessionId, buildAssignedNoticeText({
        childSessionId, checkout: link.checkout, projectCode: link.projectCode, childThread: thread,
      }), REPO_AGENT_INJECT_SOURCE);
      await ports.postLine(link.parentSessionId, buildAssignmentLine({
        projectCode: link.projectCode, checkout: link.checkout, childThread: thread, childSessionId, ended: false,
      }));
    },

    async onSessionEnded(sessionId) {
      const child = await ports.sessions.findSession(sessionId);
      if (!child) return;
      const of = readRepoAgentOf(parseSessionMetadata(child.metadata));
      if (!of) return;
      const moved = await updateRows(of.parent_session_id, (rows) =>
        transitionRepoAgent(rows, of.checkout, "ended", ports.now()));
      if (!moved.ok) return;
      const parent = await ports.sessions.findSession(of.parent_session_id);
      // 親が畳まれていれば何もしない (結果は子のチャンネルに残る)。
      if (!parent || parent.status !== "active") return;
      const last = await ports.lastAssistantFrame(sessionId);
      const reportedKey = readLastReportedKey(parseSessionMetadata(child.metadata));
      await ports.inject(parent.id, buildChildEndedNoticeText({
        childSessionId: sessionId, checkout: of.checkout, lastMessage: last?.text ?? null,
        alreadyReported: last !== null && reportKeyOf(last) === reportedKey,
      }), REPO_AGENT_INJECT_SOURCE);
      const childThread = await ports.childThread(sessionId);
      await ports.postLine(parent.id, buildAssignmentLine({
        projectCode: of.project_code, checkout: of.checkout, childThread,
        childSessionId: sessionId, ended: true,
      }));
    },

    async sweep(session, idle) {
      if (session.status !== "active") return;
      // 子として親へ約束した報告は、 設定で新規の担当を止めていても届ける。
      await reportChildWaiting(session, idle);
      await expire(session);
      if (!ports.settings().enabled) return;
      await retryPending(session);
      // INV-3: 副契機の依頼 inject は待機中だけ。
      if (idle) await proposeBranches(session);
    },

    async list(sessionId) {
      const session = await ports.sessions.findSession(sessionId);
      return session ? rowsOf(session) : [];
    },
  };
}

function parseActiveRepos(value: string | undefined): string[] {
  if (!value) return [];
  try {
    const parsed: unknown = JSON.parse(value);
    return Array.isArray(parsed) ? parsed.filter((item): item is string => typeof item === "string" && item.trim() !== "") : [];
  } catch {
    // 壊れた active_repos は「触ったリポなし」と同じ (副契機を出さない側に倒れる)。
    return [];
  }
}

export { isLiveRepoAgent };
