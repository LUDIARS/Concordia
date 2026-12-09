import type { SessionsRepo } from "../db/sessions-repo.js";
import { eventBus } from "../events.js";
import { AUTO_SESSION_END_INJECT_SOURCE, pickSessionEndInjectText } from "../control/auto-session-end-inject.js";
import type { SessionRow } from "../shared/types.js";
import { createChildLogger } from "../shared/logger.js";
import { readResidentMarker } from "../delegation/sidecar/lifecycle-policy.js";

export const TEARDOWN_LADDER_META_KEY = "teardown_ladder";
const DEFAULT_RETRY_SEC = 300;
const DEFAULT_FORCE_SEC = 900;
const log = createChildLogger("teardown-ladder");

export interface TeardownLadderState {
  resident_id?: string;
  resident_parent_id?: string;
  run_key: string;
  started_at: number;
  retries_sent: number;
}

function metadata(raw: string | null): Record<string, unknown> {
  if (!raw) return {};
  try { return JSON.parse(raw) as Record<string, unknown>; } catch { return {}; }
}

export function readTeardownLadder(raw: string | null): TeardownLadderState | null {
  const value = metadata(raw)[TEARDOWN_LADDER_META_KEY];
  if (!value || typeof value !== "object") return null;
  const state = value as Partial<TeardownLadderState>;
  return typeof state.run_key === "string" && typeof state.started_at === "number" && typeof state.retries_sent === "number"
    ? state as TeardownLadderState
    : null;
}

/** 終了の inject を記録する (DB だけ)。 通知は emitSessionEndInject でトランザクションの後に出す。 */
async function recordSessionEndInject(sessions: SessionsRepo, session: SessionRow, runKey: string, attempt: number, now: number): Promise<string> {
  const text = pickSessionEndInjectText(session.provider);
  await sessions.appendEvent({
    session_id: session.id,
    ts: now,
    kind: "inject",
    payload: { text, source: AUTO_SESSION_END_INJECT_SOURCE, run_key: runKey, attempt },
  });
  return text;
}

function emitSessionEndInject(session: SessionRow, text: string, now: number): void {
  eventBus.emit({ type: "session.inject", target_session_id: session.id, text, source: AUTO_SESSION_END_INJECT_SOURCE, ts: now });
}

/**
 * run 単位 exactly-once で t0 inject と永続 schedule を作る。 確かめてから書くまでを 1 つのトランザクションで
 * 行い (同じ run の二重の予約を作らない)、 inject の通知はその後に出す。
 */
export async function scheduleTeardownLadder(sessions: SessionsRepo, session: SessionRow, runKey: string, now: number): Promise<boolean> {
  const text = await sessions.transaction(async (repo) => {
    const latest = await repo.findSession(session.id);
    const latestMarker = readResidentMarker(latest?.metadata ?? null);
    if ((readResidentMarker(session.metadata) || latestMarker) && !runKey.startsWith("resident:")) return null;
    if (runKey.startsWith("resident:")) {
      const expected = readResidentMarker(session.metadata);
      if (!expected || !latestMarker || latestMarker.id !== expected.id || latestMarker.parentId !== expected.parentId
        || latestMarker.generation !== expected.generation || runKey !== `resident:${latestMarker.generation}`) return null;
    }
    if (readTeardownLadder(session.metadata)?.run_key === runKey) return null;
    if (readTeardownLadder(latest?.metadata ?? null)?.run_key === runKey) return null;
    const injected = await recordSessionEndInject(repo, session, runKey, 0, now);
    await repo.mergeMetadata(session.id, {
      [TEARDOWN_LADDER_META_KEY]: { run_key: runKey, started_at: now, retries_sent: 0,
        ...(latestMarker ? {resident_id:latestMarker.id,resident_parent_id:latestMarker.parentId} : {}) },
    });
    return injected;
  });
  if (text === null) return false;
  emitSessionEndInject(session, text, now);
  return true;
}

export interface TeardownLadderWatchDeps {
  sessions: SessionsRepo;
  endSession: (session: SessionRow, reason: string) => Promise<unknown>;
  retrySec?: number;
  forceSec?: number;
  intervalMs?: number;
  nowSec?: () => number;
}

export function startTeardownLadderWatch(deps: TeardownLadderWatchDeps): { stop(): void } {
  const retrySec = deps.retrySec ?? Number(process.env.CONCORDIA_TEARDOWN_RETRY_SEC ?? DEFAULT_RETRY_SEC);
  const forceSec = deps.forceSec ?? Number(process.env.CONCORDIA_TEARDOWN_FORCE_SEC ?? DEFAULT_FORCE_SEC);
  if (!Number.isFinite(retrySec) || retrySec <= 0 || !Number.isFinite(forceSec) || forceSec < retrySec * 2) {
    throw new Error("invalid teardown ladder timing configuration");
  }
  const nowSec = deps.nowSec ?? (() => Math.floor(Date.now() / 1000));
  const inFlight = new Set<string>();
  const tick = async (): Promise<void> => {
    const now = nowSec();
    for (const session of await deps.sessions.listSessions({ status: "active" })) {
      const state = readTeardownLadder(session.metadata);
      if (!state || inFlight.has(session.id)) continue;
      if (state.run_key.startsWith("resident:")) {
        const marker = readResidentMarker(session.metadata);
        if (!marker || state.run_key !== `resident:${marker.generation}`
          || state.resident_id !== marker.id || state.resident_parent_id !== marker.parentId) continue;
      }
      const elapsed = now - state.started_at;
      if (elapsed >= forceSec) {
        inFlight.add(session.id);
        try {
          await deps.sessions.appendEvent({ session_id: session.id, ts: now, kind: "teardown_forced", payload: { run_key: state.run_key, elapsed_sec: elapsed } });
          await deps.endSession(session, "teardown ladder forced");
        } finally {
          inFlight.delete(session.id);
        }
        continue;
      }
      const dueRetries = Math.min(2, Math.floor(elapsed / retrySec));
      if (dueRetries <= state.retries_sent) continue;
      const text = await deps.sessions.transaction(async (repo) => {
        const injected = await recordSessionEndInject(repo, session, state.run_key, dueRetries, now);
        await repo.mergeMetadata(session.id, {
          [TEARDOWN_LADDER_META_KEY]: { ...state, retries_sent: dueRetries },
        });
        return injected;
      });
      emitSessionEndInject(session, text, now);
    }
  };
  const timer = setInterval(() => {
    void tick().catch((error) => log.warn({ error }, "teardown ladder tick failed"));
  }, deps.intervalMs ?? 30_000);
  timer.unref?.();
  return { stop: () => clearInterval(timer) };
}
