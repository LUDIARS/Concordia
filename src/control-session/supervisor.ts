/**
 * 管制の巡回。1 周ごとに singleton の起動・復旧、退役世代への終了案内、進捗ボードの上書き、
 * 停止の要約の送信を行う。OFF なら管制セッションへ終了を促して保持者を消す。
 *
 * @implements spec/feature/control-session.md — 1. singleton / 2. 進捗ボード / 4. 追加指示 / 6. ON / OFF / CC-CTL-INV-01 / CC-CTL-INV-02 / CC-CTL-INV-04
 */
import type { SessionRow } from "../shared/types.js";
import type { ControlBoardRepo } from "./board-repo.js";
import { projectBoardEntry } from "./board-projection.js";
import { nextControlHolder, type ControlHolderStore } from "./holder-store.js";
import { checkInstructionEligibility, type EligibilityProbes } from "./instruction-eligibility.js";
import { decideControlSingleton, spawnIdOf } from "./singleton-policy.js";
import { CONTROL_DIGEST_LIMIT, digestKey, renderStallDigest, selectStalledRows } from "./stall-digest.js";
import type { Awaitable } from "../shared/awaitable.js";

export const CONTROL_SUPERVISOR_SOURCE = "auto:control-supervisor";
/** 起動を待つ上限。超えたら失敗として巡回を続ける (保持者は記録済みなので猶予内に重ねて起動しない)。 */
export const CONTROL_SPAWN_TIMEOUT_MS = 60 * 1000;
export const CONTROL_RETIRE_NOTICE = "[管制] 管制セッションは別の世代へ交代したか OFF になりました。作業を終えて、このセッションを終了してください。";

export interface ControlSupervisorDeps {
  isEnabled(): boolean;
  /**
   * Cc 内の常駐 Claude 管制セッション本体を動かすか (Cc v5、設定 session.control_session_body_enabled、既定 false)。
   * false の間は singleton の起動と停止要約の送信をせず、保持者がいれば終了案内を送って保持者だけ消す。
   * ボードの更新は isEnabled だけで決まる。未注入は true (v4 までの動き)。
   */
  isBodyEnabled?(): boolean;
  sessions: { findAllActive(): Awaitable<SessionRow[]> };
  holders: ControlHolderStore;
  board: ControlBoardRepo;
  projectOf(session: SessionRow): string;
  latestStat(sessionId: string): Promise<{ ts: number; payload: string } | null>;
  lastActivitySec(sessionId: string): Awaitable<number | null>;
  /** 管制セッションを起動する。spawnId は保持者へ先に記録済み。 */
  spawnControl(input: { spawnId: string; generation: number }): Promise<{ ok: true } | { ok: false; error: string }>;
  newSpawnId(): string;
  /** spawnControl を待つ上限 (既定 CONTROL_SPAWN_TIMEOUT_MS)。 */
  spawnTimeoutMs?: number;
  /** 管制セッションへの案内・要約。届けられなければ false。 */
  injectToControl(sessionId: string, text: string): Awaitable<boolean>;
  probes: EligibilityProbes;
  now(): number;
  log: { info(message: string): void; warn(message: string): void };
}

export interface ControlTickReport {
  enabled: boolean;
  controlSessionId: string | null;
  spawned: boolean;
  boardRows: number;
  digested: string[];
}

export function createControlSupervisor(deps: ControlSupervisorDeps) {
  function liveBySpawnId(active: readonly SessionRow[], spawnId: string): SessionRow | null {
    return active.find((s) => spawnIdOf(s.metadata) === spawnId) ?? null;
  }

  /** いまの保持者 (と退役世代) の spawn ID で動いているセッションか。 */
  function isControlSession(session: Pick<SessionRow, "metadata">): boolean {
    const spawnId = spawnIdOf(session.metadata);
    if (!spawnId) return false;
    const holder = deps.holders.read();
    return !!holder && (holder.spawn_id === spawnId || holder.retired.some((r) => r.spawn_id === spawnId));
  }

  async function currentControlSessionId(): Promise<string | null> {
    const holder = deps.holders.read();
    return holder ? liveBySpawnId(await deps.sessions.findAllActive(), holder.spawn_id)?.id ?? null : null;
  }

  async function retire(active: readonly SessionRow[], options: { keepBoard: boolean } = { keepBoard: false }): Promise<void> {
    const holder = deps.holders.read();
    if (!holder) return;
    const live = liveBySpawnId(active, holder.spawn_id);
    if (live) await deps.injectToControl(live.id, CONTROL_RETIRE_NOTICE);
    await deps.holders.clear();
    if (!options.keepBoard) await deps.board.clear();
    deps.log.info(options.keepBoard ? "control session body disabled: holder cleared, board kept" : "control session disabled: holder cleared");
  }

  /** 起動の準備や spawn が返らなくても巡回 (ボード更新・まとめ) を止めない。 */
  async function spawnWithTimeout(input: { spawnId: string; generation: number }): Promise<{ ok: true } | { ok: false; error: string }> {
    const timeoutMs = deps.spawnTimeoutMs ?? CONTROL_SPAWN_TIMEOUT_MS;
    let timer: ReturnType<typeof setTimeout> | null = null;
    const timeout = new Promise<{ ok: false; error: string }>((resolve) => {
      timer = setTimeout(() => resolve({ ok: false, error: `spawn did not return within ${timeoutMs} ms` }), timeoutMs);
      timer.unref?.();
    });
    try {
      return await Promise.race([
        deps.spawnControl(input).catch((error: unknown) => ({ ok: false as const, error: String(error) })),
        timeout,
      ]);
    } finally {
      if (timer) clearTimeout(timer);
    }
  }

  async function ensureSingleton(active: readonly SessionRow[], nowMs: number): Promise<{ id: string | null; spawned: boolean }> {
    const holder = deps.holders.read();
    const live = holder ? liveBySpawnId(active, holder.spawn_id) : null;
    const decision = decideControlSingleton({ holder, liveSessionId: live?.id ?? null, nowMs });
    if (decision.action === "keep") return { id: decision.sessionId, spawned: false };
    if (decision.action === "wait") return { id: null, spawned: false };
    // 起動の意図を先に記録する。起動の途中で落ちても猶予内に重ねて起動しない。
    const next = nextControlHolder(holder, deps.newSpawnId(), nowMs);
    await deps.holders.write(next);
    const result = await spawnWithTimeout({ spawnId: next.spawn_id, generation: next.generation });
    if (result.ok) deps.log.info(`control session spawned generation=${next.generation} reason=${decision.reason}`);
    else deps.log.warn(`control session spawn failed generation=${next.generation}: ${result.error}`);
    return { id: null, spawned: result.ok };
  }

  async function notifyRetired(active: readonly SessionRow[]): Promise<void> {
    const holder = deps.holders.read();
    for (const retired of holder?.retired ?? []) {
      if (retired.notified) continue;
      const live = liveBySpawnId(active, retired.spawn_id);
      if (live && await deps.injectToControl(live.id, CONTROL_RETIRE_NOTICE)) await deps.holders.markRetiredNotified(retired.spawn_id);
    }
  }

  async function refreshBoard(active: readonly SessionRow[], nowMs: number): Promise<number> {
    const targets = active.filter((s) => !isControlSession(s));
    const nowSec = Math.floor(nowMs / 1000);
    for (const session of targets) {
      await deps.board.upsert(projectBoardEntry({
        session, project: deps.projectOf(session), sideStat: await deps.latestStat(session.id),
        lastActivitySec: await deps.lastActivitySec(session.id), nowSec,
      }));
    }
    await deps.board.retainOnly(targets.map((s) => s.id));
    return targets.length;
  }

  async function sendDigest(controlId: string, active: readonly SessionRow[]): Promise<string[]> {
    const byId = new Map(active.map((s) => [s.id, s]));
    const eligible = [];
    for (const row of selectStalledRows(await deps.board.list())) {
      if (eligible.length >= CONTROL_DIGEST_LIMIT) break;
      const check = await checkInstructionEligibility(byId.get(row.session_id) ?? null, deps.probes);
      if (check.ok) eligible.push(row);
    }
    if (!eligible.length) return [];
    if (!await deps.injectToControl(controlId, renderStallDigest(eligible))) return [];
    for (const row of eligible) await deps.board.markDigested(row.session_id, digestKey(row));
    return eligible.map((row) => row.session_id);
  }

  async function runOnce(): Promise<ControlTickReport> {
    const active = await deps.sessions.findAllActive();
    if (!deps.isEnabled()) {
      await retire(active);
      return { enabled: false, controlSessionId: null, spawned: false, boardRows: 0, digested: [] };
    }
    const nowMs = deps.now();
    if (deps.isBodyEnabled?.() === false) {
      // v5: 判断の担い手は dots (カードの捌き) と巡回。本体は起動せず、ボード・巡回・まとめは今のまま (実装メモ 8)。
      // 保持者を消すと退役世代の記録も消えるので、先に退役世代へ案内してから現役の保持者へ終了を案内する。
      await notifyRetired(active);
      await retire(active, { keepBoard: true });
      const boardRows = await refreshBoard(active, nowMs);
      return { enabled: true, controlSessionId: null, spawned: false, boardRows, digested: [] };
    }
    const singleton = await ensureSingleton(active, nowMs);
    await notifyRetired(active);
    const boardRows = await refreshBoard(active, nowMs);
    const digested = singleton.id ? await sendDigest(singleton.id, active) : [];
    return { enabled: true, controlSessionId: singleton.id, spawned: singleton.spawned, boardRows, digested };
  }

  return { runOnce, isControlSession, currentControlSessionId };
}

export type ControlSupervisor = ReturnType<typeof createControlSupervisor>;
