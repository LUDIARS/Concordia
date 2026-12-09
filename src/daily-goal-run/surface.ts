/**
 * 操作面の口 (DailyGoalSurfacePort) を service と社員名簿から組み立てる。
 *
 * @implements spec/feature/daily-goal-run.md — 1. 投稿 / 2. 聞き返し / 5. 不調の通知 / 6. 人間の停止 / 8. まとめの再送
 *
 * 役職は操作のたびに名簿を live 参照する。 登録してもセッションは起動しない。
 */

import { CHANNEL_TOPIC } from "./post-replies.js";
import type { GoalActor } from "./domain.js";
import type { Awaitable } from "../shared/awaitable.js";
import type { DailyGoalRunService } from "./service.js";
import type { DailyGoalSurfacePort, SurfaceActor } from "./surface-port.js";

export function createDailyGoalSurface(service: DailyGoalRunService, opts: {
  roleOf: (userId: string) => Awaitable<GoalActor["role"]>;
  isEnabled: () => boolean;
  now?: () => number;
}): DailyGoalSurfacePort {
  const now = opts.now ?? Date.now;
  const actor = async (input: SurfaceActor): Promise<GoalActor> => ({ platform: "discord", ...input, role: await opts.roleOf(input.userId) });
  const { repo, alerts } = service.deps;
  return {
    isEnabled: opts.isEnabled,
    channelTopic: () => CHANNEL_TOPIC,
    intake: {
      post: async (input) => service.intake.intakePost({ text: input.text, messageId: input.messageId, actor: await actor(input.actor), now: now() }),
      edited: async (input) => service.intake.postEdited({ text: input.text, messageId: input.messageId, actor: await actor(input.actor), now: now() }),
      threadReply: async (input) => service.intake.supplementDraft({ threadId: input.threadId, text: input.text, actor: await actor(input.actor), now: now() }),
      attachThread: async (draftId, threadId) => service.intake.attachThread(draftId, threadId, now()),
    },
    stop: async (goalId, input) => service.stopByHuman(goalId, await actor(input), now()),
    resendSummary: async (date, input) => service.resendSummary(date, await actor(input), now()),
    cards: {
      pending: async (at) => repo.pendingCards(at),
      unknown: async () => repo.unknownCards(),
      content: async (card, at) => service.cardContent(card, at),
      claim: async (cardId, channelId) => repo.claimCard(cardId, channelId),
      saved: async (cardId, revision, channelId, messageId) => service.cardDelivered(cardId, revision, channelId, messageId, now()),
      rejected: async (cardId, error, at) => repo.cardRejected(cardId, error, at),
      unknownResult: async (cardId, error) => repo.cardUnknown(cardId, error),
    },
    alerts: {
      pending: async (at) => alerts.pending(at),
      content: async (alert) => service.alertContent(alert),
      claim: async (alertId) => alerts.claim(alertId),
      sent: async (alertId, messageId) => alerts.sent(alertId, messageId),
      rejected: async (alertId, error, at) => alerts.rejected(alertId, error, at),
      unknownResult: async (alertId, error) => alerts.unknownResult(alertId, error),
    },
  };
}
