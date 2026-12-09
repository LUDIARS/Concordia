/** @implements spec/feature/human-response-confirmation.md */
import type { SessionsRepo } from "../db/sessions-repo.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import { parseRequesterSource } from "./requester.js";
import { CONFIRMATION_AT_KEY, CONFIRMATION_BASELINE_KEY } from "./human-response-activity-release.js";

type ConfirmationSessions = Pick<SessionsRepo, "findSession" | "mergeMetadata" | "transaction">;
const KEY = "human_response_confirmation";

/**
 * 親セッションが人間の回答を子へ中継する inject の正規 source。
 * `relay-human:<親 session id>` または `relay-human:<親 session id>:<回答者の表示名>`。
 * 自由形式 (例 "neco (親 … 経由)") は人間の出所として扱わない。
 */
export const RELAY_HUMAN_SOURCE_PREFIX = "relay-human:";

export function parseRelayHumanSource(source: unknown): { parentSessionId: string; label: string | null } | null {
  if (typeof source !== "string" || !source.startsWith(RELAY_HUMAN_SOURCE_PREFIX)) return null;
  const [parentSessionId, ...rest] = source.slice(RELAY_HUMAN_SOURCE_PREFIX.length).split(":");
  if (!parentSessionId || !/^[A-Za-z0-9._-]+$/.test(parentSessionId)) return null;
  const label = rest.join(":").trim();
  return { parentSessionId, label: label || null };
}

/** Only provenance-bearing human input can reopen a confirmation cycle. */
export function humanResponseSession(event: ConcordiaEvent): string | null {
  if (event.type === "question.answered") return event.target_session_id;
  if (event.type === "session.inject"
    && (parseRequesterSource(event.source) || parseRelayHumanSource(event.source) || event.provenance?.actorId?.trim())) {
    return event.target_session_id;
  }
  // Injected prompts also appear as user transcript frames. Neither their echo nor an
  // assistant acknowledgement proves that the person has responded.
  return null;
}

function isWaiting(metadata: string | null): boolean {
  if (!metadata) return false;
  // Callers include the stalled-session sweep, which walks every active session in one
  // pass. A single unparseable metadata blob must not abort the sweep for the rest.
  let value: unknown;
  try {
    value = JSON.parse(metadata);
  } catch {
    return false;
  }
  if (!value || typeof value !== "object" || Array.isArray(value)) return false;
  return (value as Record<string, unknown>)[KEY] === true;
}

export async function isWaitingForHumanResponse(repo: Pick<SessionsRepo, "findSession">, sessionId: string): Promise<boolean> {
  const session = await repo.findSession(sessionId);
  return session ? isWaiting(session.metadata) : false;
}

/**
 * Claim before emitting: reentrant replies cannot send twice. 確かめてから書くまでを 1 つの書き込みの
 * トランザクションで行うので、 並んだ 2 つの返答のうち確認を取れるのは 1 つだけ。
 */
export function claimHumanResponseConfirmation(repo: ConfirmationSessions, sessionId: string): Promise<boolean> {
  return repo.transaction(async (tx) => {
    const session = await tx.findSession(sessionId);
    if (!session || session.status !== "active" || isWaiting(session.metadata)) return false;
    // 確認の時刻を残し、前の周期の基準は捨てる (観測された動きでの解除は human-response-activity-release.ts)。
    await tx.mergeMetadata(sessionId, { [KEY]: true, [CONFIRMATION_AT_KEY]: Math.floor(Date.now() / 1000), [CONFIRMATION_BASELINE_KEY]: null });
    await tx.mergeMetadata(sessionId,{ human_response_confirmation_source:"explicit_human_confirmation" });
    return true;
  });
}

export function startHumanResponseConfirmation(
  repo: ConfirmationSessions,
  log?: { warn: (message: string) => void },
): { stop(): void } {
  const release = async (sessionId: string): Promise<void> => {
    const session = await repo.findSession(sessionId);
    if (!session || !isWaiting(session.metadata)) return;
    await repo.mergeMetadata(sessionId, { [KEY]: false });
  };
  const unsubscribe = eventBus.subscribe((event) => {
    const sessionId = humanResponseSession(event);
    if (!sessionId) return;
    return release(sessionId).catch((error) => log?.warn(`human response confirmation release failed session=${sessionId}: ${String(error)}`));
  });
  return { stop: unsubscribe };
}
/** Recover only attributed nudge latches. Ambiguous legacy booleans can also be
 * genuine runtime/checkResidual questions and must survive until human input. */
export async function recoverLegacyNudgeConfirmations(repo: Pick<SessionsRepo,"findAllActive" | "updateMetadata">): Promise<void> {
  for (const session of await repo.findAllActive()) await repo.updateMetadata(session.id,(metadata) => {
    if (metadata[KEY] !== true || metadata.human_response_confirmation_source !== "auto:stall-nudge") return metadata;
    return { ...metadata,[KEY]:false,legacy_nudge_confirmation_recovered:true };
  });
}
