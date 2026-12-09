/** @implements CC-SESSION-WORK-PHASES — atomic reporting of the assessed stage. */
// @spec セッションの設計・開始確認・実装・調整
import type { SessionsRepo } from "../db/sessions-repo.js";
import { appendProgressStatusEvent } from "../session-plan/progress-status-event.js";
import { readSessionWorkPhase, transitionWorkPhase, WORK_PHASE_KEY, WorkPhaseInvalid, type WorkPhaseUpdate, type WorkPhaseView } from "./session-work-phase.js";

type PhaseSessions = Pick<SessionsRepo, "transaction">;

export function updateSessionWorkPhase(repo: PhaseSessions, sessionId: string, input: WorkPhaseUpdate, now: number): Promise<WorkPhaseView> {
  // Both the binding and revision are read under the same write transaction.
  return repo.transaction(async (tx) => {
    const session = await tx.findSession(sessionId);
    if (!session) throw new WorkPhaseInvalid("session_not_found");
    if (session.status === "ended" || session.status === "abandoned") throw new WorkPhaseInvalid("session_inactive");
    const metadata: unknown = session.metadata ? JSON.parse(session.metadata) : {};
    if (!metadata || typeof metadata !== "object" || Array.isArray(metadata)) throw new Error("invalid session metadata");
    const record = transitionWorkPhase(session, input, now);
    const next = { ...(metadata as Record<string, unknown>), [WORK_PHASE_KEY]: record };
    await tx.setMetadata(sessionId, JSON.stringify(next));
    await tx.appendEvent({ session_id: sessionId, ts: now, kind: "work_phase_changed", payload: {
      phase: record.phase, revision: record.revision,
      // Evidence remains in the bounded state; timeline does not duplicate human conversation.
    } });
    const view = readSessionWorkPhase({ ...session, metadata: JSON.stringify(next) });
    // 質問の pending_question と同じく、画面が読む JSON をイベントで残す。チャンネル名用の work_phase_changed は残す。
    await appendProgressStatusEvent(tx, { sessionId, now, metadata: next, workPhase: view });
    return view;
  });
}
