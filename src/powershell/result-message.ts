/**
 * 実行結果を返信の本文と添付へ組み立てる (純関数)。 入力は伏せ字済みであること。
 *
 * @implements CC-PSRUN-05
 */

import { BLOCK_CATEGORY_LABEL } from "./command-policy.js";
import type { PowerShellExecution, PowerShellOutcome } from "./types.js";

export interface PowerShellReply {
  ok: boolean;
  content: string;
  files: Array<{ name: string; text: string }>;
}

const STDOUT_INLINE = 1200;
const STDERR_INLINE = 500;

function block(title: string, text: string, limit: number): string {
  // 出力内の ``` で枠が閉じないようにする。 言語は text (結果へのリアクションで実行されない)。
  const safe = text.replace(/```/g, "`​``").trimEnd();
  const clipped = safe.length > limit ? `${safe.slice(0, limit)}\n…(以下は添付)` : safe;
  return `**${title}**\n\`\`\`text\n${clipped}\n\`\`\``;
}

function completed(execution: PowerShellExecution): PowerShellReply {
  const seconds = (execution.durationMs / 1000).toFixed(1);
  const ok = !execution.timedOut && execution.exitCode === 0;
  const header = execution.timedOut
    ? `⏱ 時間切れで停止しました (${seconds} 秒)`
    : `${ok ? "✅" : "⚠️"} 終了コード ${execution.exitCode ?? "不明"} (${seconds} 秒)`;
  const parts = [header];
  const files: PowerShellReply["files"] = [];
  const streams = [
    ["標準出力", "stdout.txt", execution.stdout, execution.stdoutTruncated, STDOUT_INLINE],
    ["標準エラー", "stderr.txt", execution.stderr, execution.stderrTruncated, STDERR_INLINE],
  ] as const;
  for (const [title, name, text, truncated, limit] of streams) {
    if (!text.trim()) continue;
    parts.push(block(title, text, limit));
    if (text.trimEnd().length > limit || truncated) files.push({ name, text });
    if (truncated) parts.push(`${title}は上限を超えたため途中までです。`);
  }
  if (parts.length === 1) parts.push("出力はありません。");
  return { ok, content: parts.join("\n"), files };
}

export function buildPowerShellReply(outcome: PowerShellOutcome): PowerShellReply {
  switch (outcome.kind) {
    case "completed":
      return completed(outcome.execution);
    case "blocked":
      return {
        ok: false,
        content: `🚫 実行をブロックしました。理由の分類: ${outcome.categories.map((c) => BLOCK_CATEGORY_LABEL[c]).join(" / ")}`,
        files: [],
      };
    case "denied":
    case "rejected":
      return { ok: false, content: `⚠️ ${outcome.reason}`, files: [] };
    case "failed":
      return { ok: false, content: `⚠️ PowerShell を起動できませんでした: ${outcome.reason.slice(0, 500)}`, files: [] };
  }
}
