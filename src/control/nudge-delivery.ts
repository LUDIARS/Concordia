/** Delivery suppression is not a human response gate; AI activity reopens it. */
import type { SessionsRepo } from "../db/sessions-repo.js";
import { eventBus } from "../events.js";
import { AUTO_CONFIRM_STRIKES_KEY } from "./auto-confirm-strikes.js";
export function readNudgeProgress(metadata:string | null): number {
  try { return Number((JSON.parse(metadata ?? "{}") as Record<string,unknown>).cc_nudge_progress_at ?? 0); }
  catch { return 0; }
}
export function startNudgeProgress(
  repo:Pick<SessionsRepo,"findSession" | "mergeMetadata">,
  log?: { warn: (message: string) => void },
): {stop():void} {
  const record = async (id: string, ts: number): Promise<void> => {
    const session = await repo.findSession(id);
    // 再配信・古い通知では停止を解除しない。通常の AI 発言も進展ではない。
    if (session && ts * 1000 > readNudgeProgress(session.metadata)) {
      await repo.mergeMetadata(id, { cc_nudge_progress_at: ts * 1000, [AUTO_CONFIRM_STRIKES_KEY]: 0 });
    }
  };
  return { stop:eventBus.subscribe((event) => {
    const id = event.type === "delegation.run_changed" ? event.parent_session_id
      : event.type === "taskflow.completion_detected" ? event.session_id
      : event.type === "session.inject" && /^revisor/.test(event.source ?? "") ? event.target_session_id : null;
    if (!id) return;
    return record(id, event.ts).catch((error) => log?.warn(`nudge progress record failed session=${id}: ${String(error)}`));
  }) };
}
export async function claimNudgeDelivery(repo: Pick<SessionsRepo,"findSession" | "updateMetadata">,
  sessionId: string, activityMs: number, nowMs: number, cooldownMs = 0): Promise<boolean> {
  let claimed = false;
  await repo.updateMetadata(sessionId,(metadata) => {
    const last = metadata.cc_nudge_delivery as { activityMs?: number; sentAt?: number } | undefined;
    if (typeof last?.sentAt === "number" && nowMs - last.sentAt < cooldownMs) return metadata;
    if (last && typeof last.activityMs === "number" && activityMs <= last.activityMs
      && Number(metadata.cc_nudge_progress_at ?? 0) <= Number(last.sentAt ?? 0)) return metadata;
    claimed = true;
    return { ...metadata,cc_nudge_delivery:{ activityMs,sentAt:nowMs } };
  });
  return claimed;
}
