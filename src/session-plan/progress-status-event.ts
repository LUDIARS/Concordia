/**
 * 進捗と状態の JSON を session_events に足す。
 * 質問の pending_question と同じく、WebUI はこの payload を読む。
 * Discord の question.posted もチャット投稿も作らない。
 *
 * @implements CC-PROGRESS-STATUS-01
 */

import type { SessionsRepo } from "../db/sessions-repo.js";
import type { WorkPhaseView } from "../work/session-work-phase.js";
import { buildProgressStatusDocument, PROGRESS_STATUS_KIND } from "./progress-status-document.js";

export async function appendProgressStatusEvent(
  repo: Pick<SessionsRepo, "appendEvent">,
  input: { sessionId: string; now: number; metadata: unknown; workPhase: WorkPhaseView },
): Promise<void> {
  await repo.appendEvent({
    session_id: input.sessionId,
    ts: input.now,
    kind: PROGRESS_STATUS_KIND,
    payload: buildProgressStatusDocument(input.metadata, input.workPhase),
  });
}
