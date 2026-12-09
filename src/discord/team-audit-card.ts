// team.created / team.changed の変更内容を、 team の AI通知 面 (team_surfaces
// の surface='AI通知' に保存済み channel_id) へ監査カードとして投稿する。
//
// - 呼び出し元 runtime が会社所有権を検証し、対象 guild へだけ投稿する。
// - 同一イベントの再配信/bot 再起動で二重投稿しないよう、 team_audit_posts への
//   claim (INSERT ... ON CONFLICT DO NOTHING) を「投稿 1 回」の唯一の関門にする。
// - AI通知 面が未プロビジョニングなら安全にスキップする (エラーにしない)。

import { EmbedBuilder, type Guild } from "discord.js";
import type { TeamsRepo } from "../db/teams-repo.js";
import type { MemberResult } from "../team-role-assignments/assign.js";
import type { RoleAssignmentAction } from "../team-role-assignments/policy.js";

export interface TeamAuditCardDeps {
  guild: Guild;
  teamsRepo: TeamsRepo;
  log: { info: (m: string) => void; warn: (m: string) => void };
  /** @deprecated 呼び出し元で会社所有権を検証する。後方互換のため受け付ける。 */
  subsidiary?: boolean;
}

export type TeamAuditCardInput =
  | { kind: "created"; eventId: string; teamId: string; name: string; slug: string; ts: number }
  | { kind: "changed"; eventId: string; teamId: string; fields: string[]; ts: number }
  | { kind: "role-assignment"; eventId: string; teamId: string; roleId: string; action: RoleAssignmentAction; statuses: MemberResult["status"][] };

function dedupeKeyFor(input: TeamAuditCardInput): string {
  return `${input.kind}:${input.eventId}`;
}

function renderCard(input: TeamAuditCardInput): { embeds: EmbedBuilder[] } {
  if (input.kind === "role-assignment") {
    const counts = new Map<string, number>();
    for (const status of input.statuses) counts.set(status, (counts.get(status) ?? 0) + 1);
    const summary = [...counts].map(([status, count]) => `${status} ${count}件`).join(" / ");
    return { embeds: [new EmbedBuilder().setTitle(input.action === "add" ? "チームロール付与" : "チームロール解除")
      .setDescription(`ロール ID \`${input.roleId}\`\n${summary}`)
      .setFooter({ text: `監査 ID ${input.eventId}` })] };
  }
  if (input.kind === "created") {
    return {
      embeds: [new EmbedBuilder()
        .setTitle("Team created")
        .setDescription(`\`${input.name}\` (${input.slug})`)
        .setColor(0x57f287)],
    };
  }
  return {
    embeds: [new EmbedBuilder()
      .setTitle("Team settings changed")
      .setDescription(`Fields: ${input.fields.join(", ")}`)
      .setColor(0xfee75c)],
  };
}

/**
 * team.created / team.changed の監査カードを AI通知 面へ 1 回だけ投稿する。
 *
 * AI通知 面が存在することを確認してから dedupe を claim する。面が未プロビジョニングで
 * claim してしまうと、後で面が用意されても再配信時に投稿できなくなるため。
 */
export async function postTeamAuditCard(deps: TeamAuditCardDeps, input: TeamAuditCardInput): Promise<void> {
  const dedupeKey = dedupeKeyFor(input);
  const channelId = await deps.teamsRepo.surfaceChannelId(input.teamId, "AI通知");
  if (!channelId) {
    deps.log.info(`team-audit-card: AI通知 surface missing for team=${input.teamId}, skip`);
    return;
  }

  if (!(await deps.teamsRepo.claimAuditPost(dedupeKey, input.teamId))) {
    deps.log.info(`team-audit-card: skip duplicate ${dedupeKey}`);
    return;
  }

  try {
    const channel = await deps.guild.channels.fetch(channelId).catch(() => null);
    if (!channel?.isTextBased() || !("send" in channel) || (input.kind === "role-assignment" && channel.guildId !== deps.guild.id)) {
      deps.log.warn(`team-audit-card: AI通知 channel ${channelId} not text-based for team=${input.teamId}`);
      return;
    }
    await channel.send({ ...renderCard(input), allowedMentions: { parse: [] } });
    deps.log.info(`team-audit-card: posted ${dedupeKey}`);
  } catch (e) {
    deps.log.warn(`team-audit-card: post failed team=${input.teamId}: ${(e as Error).message}`);
  }
}
