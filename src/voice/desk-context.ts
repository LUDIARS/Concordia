import type { DeskService } from "../desk/service.js";
import type { ControlCard } from "../control-cards/card-domain.js";
import { shortenSpeech } from "./buddy-policy.js";
import type { BuddyContext } from "./ports.js";

export function readBuddyContext(desk: DeskService, openCards: readonly ControlCard[]): BuddyContext {
  return {
    recentRequests: desk.list(12).map(request => ({ title: shortenSpeech(request.body.split(/\r?\n/u, 1)[0] ?? "", 100), state: request.state })),
    openCardCount: openCards.length,
    openCardSummaries: openCards.slice(0, 8).map(card => shortenSpeech(card.summary, 120)),
    projects: desk.projects(),
  };
}
