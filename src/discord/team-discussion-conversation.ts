// @spec チーム相談のファシリテーション
import type { Database } from "better-sqlite3";
import type { Guild } from "discord.js";
import type { DbQueryable } from "../db/port/types.js";
import { TeamsRepo } from "../db/teams-repo.js";
import { discussionFacilitator, type DiscussionRunner } from "../team-discussion-conversation/conversation.js";
import { DiscussionFacilitationRepository } from "../team-discussion-conversation/repository.js";
import { DiscussionDailyRepository } from "../team-discussion-conversation/daily-repository.js";
import { createDiscussionLinkReader } from "../team-discussion-conversation/discussion-link-reader.js";
import { readDiscordEvaluationImages } from "../team-discussion-conversation/discord-evaluation-images.js";
import { discussionLinkCache } from "../team-discussion-conversation/link-cache.js";
import { createTeamAttachmentFetcher } from "./team-attachment-fetcher.js";
import { teamAttachmentReaderForRest } from "./team-attachment-reader.js";
import { discordDiscussionDelivery } from "./team-discussion-delivery.js";
import { discussionOwner } from "./team-discussion.js";

export function startTeamDiscussionFacilitation(input: {
  db: Database;
  dbPort: DbQueryable;
  guild: Guild;
  subsidiaryId: string | null;
  ownsTeam: (teamId: string) => boolean;
  historyReady: (teamId: string) => boolean;
  run: DiscussionRunner;
  supportsImageInput?: boolean;
  warn: (message: string) => void;
}) {
  const repo = new DiscussionFacilitationRepository(input.dbPort, input.guild.id, input.subsidiaryId);
  const teamsRepo = new TeamsRepo(input.dbPort);
  const ownerOf = (channel: string, category: string | null) => discussionOwner(input.db, channel, category);
  const evidence = {
    readLink: createDiscussionLinkReader(),
    cache: discussionLinkCache(input.dbPort),
    readImages: input.supportsImageInput ? readDiscordEvaluationImages(createTeamAttachmentFetcher({
      reader: teamAttachmentReaderForRest(input.guild.client.rest),
      log: { warn: input.warn },
    })) : undefined,
  };
  const deliver = discordDiscussionDelivery({
    ...input,
    ownerOf,
    daily: new DiscussionDailyRepository(input.dbPort, input.guild.id),
    noticeChannelId: teamId => teamsRepo.surfaceChannelId(teamId, "AI通知"),
    noticeOwnerOf: async (channel, category) => {
      const team = await teamsRepo.findBySurfaceChannelId(channel);
      return category && team?.discord_category_id === category ? team.id : null;
    },
  });
  const worker = discussionFacilitator({ ...input, repo, evidence, deliver });
  const timer = setInterval(() => { void worker.tick(); }, 3000);
  timer.unref();
  return {
    stop(): Promise<void> {
      clearInterval(timer);
      return worker.stop();
    },
  };
}
