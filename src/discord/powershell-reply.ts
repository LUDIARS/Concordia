/**
 * PowerShell の実行結果を Discord の返信の形にする。 出力にメンションが混じっても飛ばさない。
 *
 * @implements CC-PSRUN-05
 */

import { AttachmentBuilder } from "discord.js";
import type { PowerShellReply } from "../powershell/result-message.js";

const DISCORD_CONTENT_LIMIT = 2000;

export function toDiscordPowerShellReply(reply: PowerShellReply) {
  return {
    content: reply.content.slice(0, DISCORD_CONTENT_LIMIT),
    files: reply.files.map((file) => new AttachmentBuilder(Buffer.from(file.text, "utf8"), { name: file.name })),
    allowedMentions: { parse: [] as never[], repliedUser: false },
  };
}
