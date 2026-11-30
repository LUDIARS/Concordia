import type { Database } from "better-sqlite3";
import { DiscussionDailyRepository } from "./daily-repository.js";
import { matchesDiscussionRepostDay, discussionRepostDay } from "./repost-day.js";
import { deliveredDiscussionSummaries } from "./repost-repository.js";
import { DiscussionDeliveryRejected, type DiscussionDeliver } from "./conversation.js";

type RepostResult = { guildId: string; channelId: string } & (
  { status: "already_daily" }
  | { status: "delivered" | "rejected" | "retryable"; messageIds: string[] }
);

export async function repostDiscussionNotices(input: {
  db: Database;
  teamId: string;
  day: string;
  deliver: (guildId: string) => DiscussionDeliver | Promise<DiscussionDeliver>;
  signal: AbortSignal;
}): Promise<RepostResult[]> {
  const day = discussionRepostDay(input.day);
  const results: RepostResult[] = [];
  for (const summary of deliveredDiscussionSummaries(input.db, input.teamId)) {
    if (!matchesDiscussionRepostDay(summary.through, day)) continue;
    const range = { ...summary, day };
    const target = { guildId: summary.guildId, channelId: summary.channelId };
    const daily = new DiscussionDailyRepository(input.db, summary.guildId);
    if (daily.hasDifferentRange(range)) {
      results.push({ ...target, status: "already_daily" });
      continue;
    }

    const messageIds: string[] = [];
    try {
      input.signal.throwIfAborted();
      const deliver = await input.deliver(summary.guildId);
      for (let part = 0; ; part++) {
        const receipt = await deliver({ ...range, part }, input.signal);
        if (!receipt) {
          results.push({ ...target, status: "retryable", messageIds });
          break;
        }
        messageIds.push(receipt.id);
        if (receipt.last) {
          results.push({ ...target, status: "delivered", messageIds });
          break;
        }
      }
    } catch (error) {
      results.push({ ...target, status: error instanceof DiscussionDeliveryRejected ? "rejected" : "retryable", messageIds });
    }
  }
  return results;
}
