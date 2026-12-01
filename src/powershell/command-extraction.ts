/**
 * Discord のメッセージ本文から、PowerShell で実行するテキストを取り出す (純関数)。
 * 実行するのはコードブロックの中身だけ。 地の文やインラインコードは実行しない
 * (お礼のつもりのリアクションで発言がそのまま動かないように)。
 *
 * @implements CC-PSRUN-02
 */

export type CommandExtraction =
  | { ok: true; command: string }
  | { ok: false; reason: string };

const FENCE = /```(?:([A-Za-z0-9_+.#-]*)[ \t]*\r?\n)?([\s\S]*?)```/g;
const RUNNABLE_LANGUAGES: ReadonlySet<string> = new Set(["", "powershell", "ps1", "ps", "pwsh"]);

export function extractPowerShellCommand(message: string): CommandExtraction {
  const text = message.trim();
  if (!text) return { ok: false, reason: "対象のメッセージに実行できる本文がありません。" };

  const fenceCount = text.split("```").length - 1;
  if (fenceCount === 0) {
    return { ok: false, reason: "コードブロックが無いため実行しません。実行するテキストはコードブロックにしてください。" };
  }
  if (fenceCount % 2 !== 0) {
    return { ok: false, reason: "閉じていないコードブロックがあるため実行しません。" };
  }
  const blocks = [...text.matchAll(FENCE)].map((match) => ({
    language: (match[1] ?? "").toLowerCase(),
    body: match[2] ?? "",
  }));
  const runnable = blocks.filter((block) => RUNNABLE_LANGUAGES.has(block.language));
  if (runnable.length === 0) {
    return { ok: false, reason: "PowerShell 以外の言語のコードブロックは実行しません。" };
  }
  if (runnable.length > 1) {
    return { ok: false, reason: "コードブロックが複数あるため、どれを実行するか決められません。" };
  }
  return nonEmpty(runnable[0]!.body);
}

function nonEmpty(command: string): CommandExtraction {
  const trimmed = command.trim();
  return trimmed ? { ok: true, command: trimmed } : { ok: false, reason: "実行する中身が空です。" };
}
