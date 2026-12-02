import { ChannelType, type Message } from "discord.js";
import type { TeamsRepo } from "../db/teams-repo.js";
import { discordRequestKey, parseDeskMessage } from "../desk/desk-request-policy.js";
import type { DeskDiscordPort } from "../desk/discord-port.js";
import { resolveTeamDeskProject, type TeamDeskProject } from "../desk/team-project-policy.js";
import { TEAM_AI_REQUEST } from "./team-surface-names.js";

export interface TeamAiRequests {
  teams: Pick<TeamsRepo, "find" | "findBySurfaceChannelId" | "repos" | "surfaceChannelId">;
  projects(): readonly TeamDeskProject[];
  transaction<T>(write: () => T): T;
}

export function teamAiRequestOwner(settings: TeamAiRequests, guildId: string, message: Message): string | null {
  if (message.guildId !== guildId || message.channel.type !== ChannelType.GuildText) return null;
  const team = settings.teams.findBySurfaceChannelId(message.channelId);
  if (!team || team.subsidiary_id !== null || !team.discord_category_id || team.discord_category_id !== message.channel.parentId) return null;
  return settings.teams.surfaceChannelId(team.id, TEAM_AI_REQUEST) === message.channelId ? team.id : null;
}

export async function handleTeamAiRequest(input: {
  settings: TeamAiRequests;
  teamId: string;
  message: Message;
  allowed?: (userId: string) => boolean;
  port: DeskDiscordPort;
  track(requestId: string, teamId: string): void;
}): Promise<void> {
  const { message } = input;
  if (message.author.bot || message.webhookId || message.system || !message.guildId) return;
  const reply = (content: string) => message.reply({ content, allowedMentions: { parse: [], repliedUser: false } });
  if (input.allowed?.(message.author.id) !== true) {
    await reply("依頼にはセッション起動権限が必要です。");
    return;
  }
  const project = resolveTeamDeskProject(input.settings.teams.repos(input.teamId), input.settings.projects());
  if (!project) {
    await reply("依頼先を確定できません。チームのリポジトリ割り当てを確認してください。");
    return;
  }
  const parsed = parseDeskMessage(message.content);
  const requestKey = discordRequestKey(message.guildId, message.id);
  if (!requestKey || !parsed.body) return;
  const outcome = input.settings.transaction(() => {
    const result = input.port.submit({ requestKey, requester: message.author.id, ...parsed, project: project.code });
    if (result.kind === "created" || result.kind === "existing") input.track(result.request.id, input.teamId);
    return result;
  });
  if (outcome.kind === "disabled") await reply("依頼窓口は停止中です。");
  if (outcome.kind === "invalid") await reply(`依頼を受け付けられません。 ${outcome.problem}`);
  if (outcome.kind === "created") await reply(`依頼 ${outcome.request.id.slice(0, 8)} を受け付けました。Actio 登録後は AI作業フォーラムで確認できます。`);
}
