import type { DeskService } from "../desk/service.js";
import type { ControlCardsService } from "../control-cards/service.js";
import type Database from "better-sqlite3";
import type { DeskRequest } from "../desk/desk-request-policy.js";
import { voiceNotices } from "./notices.js";
import { isVoiceRequest, VOICE_REQUESTER } from "./voice-request-key.js";

export function createVoiceNoticeReader(db: Database.Database, desk: DeskService, cards: ControlCardsService) {
  // The Desk list is capped at 200 across all surfaces. Read the voice projection
  // independently so a long-running request can still announce its completion.
  const select = db.prepare("SELECT * FROM desk_requests WHERE requester = ? AND request_key GLOB 'web:voice-*'");
  return (after: number) => {
    const requests = (select.all(VOICE_REQUESTER) as DeskRequest[]).filter(row => isVoiceRequest(row.request_key));
    const notices = requests.flatMap(request => {
      const child = request.task_reference ? desk.delegationRun(request.id)?.childSessionId : null;
      const parent = !request.routing_enabled || request.delivery === "claimed" ? request.session_id : null;
      return [
        ...cards.byDeskRequest(request.id),
        ...Array.from(new Set([child, parent])).flatMap(id => id ? cards.bySession(id) : []),
      ].filter(card => card.raised_at > after && card.raised_at >= request.created_at && card.state !== "discarded")
        .map(card => ({ ...card, requestId: request.id }));
    });
    return voiceNotices(requests, notices, after);
  };
}
