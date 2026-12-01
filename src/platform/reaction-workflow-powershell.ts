/**
 * 👈 🙏 = 付けた先の本文を PowerShell で実行する予約リアクション。
 *
 * 予約なので、スキル割り当て・設定の絵文字上書き・カスタム JSON のどれよりも先に確定し、
 * 別のアクションへ付け替えられない。 権限・検査・監査は `PowerShellRunnerPort` が通す。
 *
 * @implements CC-PSRUN-01
 * @implements CC-PSRUN-02
 */

import { extractPowerShellCommand } from "../powershell/command-extraction.js";
import { buildPowerShellReply, type PowerShellReply } from "../powershell/result-message.js";
import type { PowerShellRunnerPort } from "../powershell/types.js";
import { normalizeWorkflowEmoji } from "./reaction-workflow-plan.js";

export const POWERSHELL_ACTION = "powershell-run" as const;
export const POWERSHELL_EMOJI: readonly string[] = ["👈", "🙏"];

const SKIN_TONE = /[\u{1F3FB}-\u{1F3FF}]/gu;

export function isPowerShellEmoji(emoji: string): boolean {
  const normalized = normalizeWorkflowEmoji(emoji.replace(SKIN_TONE, ""));
  return POWERSHELL_EMOJI.some((candidate) => normalizeWorkflowEmoji(candidate) === normalized);
}

export function reservedPowerShellAction(emoji: string): typeof POWERSHELL_ACTION | null {
  return isPowerShellEmoji(emoji) ? POWERSHELL_ACTION : null;
}

export interface PowerShellReactionInput {
  userId: string;
  messageText: string;
  platform?: "discord" | "slack";
  /** 実際にメッセージへ付けたリアクションか。 単発の絵文字投稿では立たない。 */
  reactionOnMessage?: boolean;
  sourceMessageId?: string;
  shareSource?: { channelId: string; messageId: string };
}

export interface PowerShellReactionRelay {
  ok: boolean;
  text: string;
  /** 本文をそのまま返信に使う形 (添付つき)。 */
  reply?: PowerShellReply;
}

const refusal = (text: string): PowerShellReactionRelay => ({ ok: false, text });

export async function runPowerShellReaction(input: {
  reaction: PowerShellReactionInput;
  subsidiary: boolean;
  runner: PowerShellRunnerPort | undefined;
  onAccept: () => void;
}): Promise<PowerShellReactionRelay> {
  const { reaction, runner, subsidiary } = input;
  if (reaction.platform !== "discord") return refusal("PowerShell の実行は本社の Discord からだけ使えます。");
  if (!reaction.reactionOnMessage) {
    return refusal("PowerShell は、実行するメッセージへ直接リアクションするか /powershell で実行してください。");
  }
  if (!runner) return refusal("この構成では PowerShell の実行が有効になっていません。");

  const actor = { platform: "discord" as const, userId: reaction.userId };
  const allowed = runner.canRun({ actor, subsidiary });
  const extraction = extractPowerShellCommand(reaction.messageText);
  // 権限の無い人には中身の事情を返さない。 拒否は use case が監査に残す。
  if (allowed && !extraction.ok) return refusal(extraction.reason);
  if (allowed) input.onAccept();
  const outcome = await runner.run({
    actor,
    route: "reaction",
    subsidiary,
    command: extraction.ok ? extraction.command : "",
    origin: {
      channelId: reaction.shareSource?.channelId ?? null,
      messageId: reaction.sourceMessageId ?? null,
    },
  });
  const reply = buildPowerShellReply(outcome);
  return { ok: reply.ok, text: reply.content, reply };
}
