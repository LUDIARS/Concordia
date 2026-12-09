import { ChannelType, type ForumChannel, type Guild, type ThreadChannel } from "discord.js";
import type { DiscordConfigRepo } from "../db/discord-repo.js";
import type { DbQueryable } from "../db/port/types.js";
import type { DeskDiscordPort } from "../desk/discord-port.js";
import { resolveTeamDeskProject } from "../desk/team-project-policy.js";
import { repositoryKey } from "../taskflow/actio-binding.js";
import { ACTIO_REFERENCE } from "../taskflow/actio-store.js";
import { definiteDiscordRejection } from "./sprint-dialogues-surface.js";
import type { TeamAiRequests } from "./team-ai-requests.js";
import { TEAM_AI_WORK } from "./team-surface-names.js";

const RECONCILE_INTERVAL_MS = 30_000;

async function findPostedTask(forum: ForumChannel, marker: string): Promise<ThreadChannel | null> {
  const candidates = (await forum.threads.fetchActive()).threads.filter(thread => thread.name === marker);
  let before: Date | undefined;
  for (let page = 0; page < 20; page++) {
    const archived = await forum.threads.fetchArchived({ limit: 100, ...(before ? { before } : {}) });
    for (const thread of archived.threads.values()) if (thread.name === marker) candidates.set(thread.id, thread);
    if (!archived.hasMore) {
      if (candidates.size > 1) throw new Error("multiple task posts need reconciliation");
      const found = candidates.first();
      if (!found) return null;
      const starter = await found.fetchStarterMessage();
      if (starter?.author.id === forum.client.user.id && !starter.webhookId && starter.content.endsWith(marker)) return found;
      throw new Error("task post author or marker does not match");
    }
    const lastTimestamp = archived.threads.last()?.archiveTimestamp;
    if (!lastTimestamp) break;
    before = new Date(lastTimestamp);
  }
  throw new Error("task post reconciliation reached its archive limit");
}

export function startTeamAiWork(input: {
  guild: Guild;
  config: DiscordConfigRepo;
  settings: TeamAiRequests;
  port: Pick<DeskDiscordPort, "get">;
  log: { warn(message: string): void };
}): { track(requestId: string, teamId: string, tx: DbQueryable): Promise<void>; stop(): void } {
  const { guild, config, settings } = input;
  const { teams } = settings;
  const prefix = `team_ai_work:${guild.id}:`;
  let stopped = false;
  let running = false;

  async function reconcile(key: string, teamId: string): Promise<void> {
    const request = await input.port.get(key.slice(prefix.length));
    const team = await teams.find(teamId);
    if (!request?.task_reference || request.task_reference.length > 100 || !ACTIO_REFERENCE.test(request.task_reference)
      || !team?.discord_category_id || team.subsidiary_id !== null) return;
    const project = resolveTeamDeskProject(await teams.repos(teamId), settings.projects());
    if (!project || project.code.toLowerCase() !== request.requested_project || project.code !== request.project_code
      || !request.routing_repo || repositoryKey(project.repoPath) !== repositoryKey(request.routing_repo)) return;
    const forumId = await teams.surfaceChannelId(teamId, TEAM_AI_WORK);
    if (!forumId) return;
    const receiptKey = `team_ai_work_receipt:${guild.id}:${request.task_reference}`;
    const marker = request.task_reference;
    // 比べて書き換える前は写しではなく DB を読む。
    const receipt = await config.read(receiptKey);
    if (await config.read(key) === null) return;
    if (receipt === null && request.state !== "running") {
      if (request.state === "finished") await config.delete(key);
      return;
    }
    if (receipt !== null && receipt !== "pending" && request.state !== "finished") return;
    const forum = await guild.channels.fetch(forumId);
    if (stopped || forum?.type !== ChannelType.GuildForum || forum.parentId !== team.discord_category_id) return;

    let thread: ThreadChannel | null;
    if (receipt === "pending") {
      thread = await findPostedTask(forum, marker);
      if (thread) await config.compareAndSwap(receiptKey, "pending", thread.id);
      else throw new Error("task post creation is unconfirmed");
    } else if (receipt !== null) {
      const found = await guild.channels.fetch(receipt);
      if (!found?.isThread() || found.parentId !== forum.id) throw new Error("saved task post does not belong to this forum");
      thread = found;
    } else {
      if (stopped || !await config.compareAndSwap(receiptKey, null, "pending")) return;
      try {
        thread = await forum.threads.create({
          name: marker,
          message: { content: `依頼 ${request.id.slice(0, 8)} の Actio タスクです。\n\n${marker}`, allowedMentions: { parse: [] } },
        });
      } catch (error) {
        if (definiteDiscordRejection(error)) await config.compareAndSwap(receiptKey, "pending", null);
        throw error;
      }
      await config.compareAndSwap(receiptKey, "pending", thread.id);
    }

    if (stopped || (await input.port.get(request.id))?.state !== "finished") return;
    if (!thread.archived || !thread.locked) await thread.edit({ archived: true, locked: true });
    await config.delete(key);
  }

  const tick = async () => {
    if (running || stopped) return;
    running = true;
    try {
      for (const [key, teamId] of Object.entries(config.all())) {
        if (stopped) break;
        if (key.startsWith(prefix)) await reconcile(key, teamId).catch(error =>
          input.log.warn(`team AI work reconciliation failed request=${key.slice(prefix.length)}: ${String(error)}`));
      }
    } finally {
      running = false;
    }
  };
  const run = () => { void tick().catch(error => input.log.warn(`team AI work scan failed: ${String(error)}`)); };
  const timer = setInterval(run, RECONCILE_INTERVAL_MS);
  timer.unref?.();
  run();
  return {
    /** 依頼の受付と同じトランザクション (tx) で、 依頼をチームの作業として覚える。 */
    async track(requestId, teamId, tx) {
      if (!stopped) await config.on(tx).compareAndSwap(`${prefix}${requestId}`, null, teamId);
    },
    stop() {
      stopped = true;
      clearInterval(timer);
    },
  };
}
