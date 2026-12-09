import { ChannelType, type Message } from "discord.js";
import type { TeamsRepo } from "../db/teams-repo.js";
import type { DbTransaction } from "../db/port/types.js";
import { discordRequestKey, parseDeskMessage } from "../desk/desk-request-policy.js";
import type { DeskDiscordPort } from "../desk/discord-port.js";
import { resolveTeamDeskProject, type TeamDeskProject } from "../desk/team-project-policy.js";
import { TEAM_AI_REQUEST } from "./team-surface-names.js";

export interface TeamAiRequests {
  teams: Pick<TeamsRepo, "find" | "findBySurfaceChannelId" | "repos" | "surfaceChannelId" | "listSurfaceBindings">;
  projects(): readonly TeamDeskProject[];
  /**
   * 依頼の受付と、 それをチームの作業として覚える書き込み (discord_config) を 1 つの書き込みのトランザクションで行う。
   * write の中では tx だけを使い、 DB 以外を待たない。
   */
  transaction<T>(write: (tx: DbTransaction) => Promise<T>): Promise<T>;
}

/** チームの AI 依頼チャンネルか (本社チームの面で、 そのチームのカテゴリの中)。 */
function ownsRequestChannel(
  binding: { subsidiary_id: string | null; discord_category_id: string | null },
  parentId: string | null,
): boolean {
  return binding.subsidiary_id === null && !!binding.discord_category_id && binding.discord_category_id === parentId;
}

/** 投稿を受け持つチーム (DB を読んで決める)。 受け持たなければ null。 */
export async function teamAiRequestOwner(settings: TeamAiRequests, guildId: string, message: Message): Promise<string | null> {
  if (message.guildId !== guildId || message.channel.type !== ChannelType.GuildText) return null;
  const team = await settings.teams.findBySurfaceChannelId(message.channelId);
  if (!team || !ownsRequestChannel(team, message.channel.parentId)) return null;
  return await settings.teams.surfaceChannelId(team.id, TEAM_AI_REQUEST) === message.channelId ? team.id : null;
}

/**
 * 受信の振り分け (`handlesMessage`) は同期で決めるため、 AI 依頼チャンネルの一覧を決まった間隔で読み直して持つ
 * (spec/design/db-port.md §9)。 受け持つかの最終の判断は `teamAiRequestOwner` が DB を読んで行う。
 */
export interface TeamAiRequestChannels {
  /** 写しの上で、 投稿が AI 依頼チャンネルのものか。 */
  handles(guildId: string, message: Message): boolean;
  refresh(): Promise<void>;
}

export function createTeamAiRequestChannels(settings: TeamAiRequests): TeamAiRequestChannels {
  let parentByChannel = new Map<string, string | null>();
  return {
    handles(guildId, message) {
      if (message.guildId !== guildId || message.channel.type !== ChannelType.GuildText) return false;
      if (!parentByChannel.has(message.channelId)) return false;
      return parentByChannel.get(message.channelId) === message.channel.parentId;
    },
    async refresh() {
      const next = new Map<string, string | null>();
      for (const binding of await settings.teams.listSurfaceBindings(TEAM_AI_REQUEST)) {
        if (ownsRequestChannel(binding, binding.discord_category_id)) next.set(binding.channel_id, binding.discord_category_id);
      }
      parentByChannel = next;
    },
  };
}

export async function handleTeamAiRequest(input: {
  settings: TeamAiRequests;
  teamId: string;
  message: Message;
  allowed?: (userId: string) => boolean;
  port: DeskDiscordPort;
  track(requestId: string, teamId: string, tx: DbTransaction): Promise<void>;
}): Promise<void> {
  const { message } = input;
  if (message.author.bot || message.webhookId || message.system || !message.guildId) return;
  const reply = (content: string) => message.reply({ content, allowedMentions: { parse: [], repliedUser: false } });
  if (input.allowed?.(message.author.id) !== true) {
    await reply("依頼にはセッション起動権限が必要です。");
    return;
  }
  const project = resolveTeamDeskProject(await input.settings.teams.repos(input.teamId), input.settings.projects());
  if (!project) {
    await reply("依頼先を確定できません。チームのリポジトリ割り当てを確認してください。");
    return;
  }
  const parsed = parseDeskMessage(message.content);
  const requestKey = discordRequestKey(message.guildId, message.id);
  if (!requestKey || !parsed.body) return;
  const outcome = await input.settings.transaction(async (tx) => {
    const result = await input.port.submit({ requestKey, requester: message.author.id, ...parsed, project: project.code }, tx);
    if (result.kind === "created" || result.kind === "existing") await input.track(result.request.id, input.teamId, tx);
    return result;
  });
  if (outcome.kind === "disabled") await reply("依頼窓口は停止中です。");
  if (outcome.kind === "invalid") await reply(`依頼を受け付けられません。 ${outcome.problem}`);
  if (outcome.kind === "created") await reply(`依頼 ${outcome.request.id.slice(0, 8)} を受け付けました。Actio 登録後は AI作業フォーラムで確認できます。`);
}
