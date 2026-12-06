import { resolveModel, type OneShotTier } from "@ludiars/one-shot";
import { runClaude, type ClaudeRunResult } from "./claude-runner.js";
import { runTextCodex } from "./patrol-codex-runner.js";
import { separateAccountTextModel, type SeparateAccountKeyPresence } from "./separate-account-text-model.js";
import { separateAccountKeyPresence } from "./separate-account-key.js";
import { separateAccountUnconfiguredMessage } from "./separate-account-auth.js";

/**
 * Opt-in text only; deliberately does not accept tools, cwd or a pinned model.
 *
 * 実行先は「別アカウントのキーが設定されている provider」だけで決める (separate-account-text-model.ts)。
 * 個人契約の残量 (使用量 API・Codex の残り枠) は読まない (別アカウント方針 C1・C2)。 失敗しても別の provider で
 * やり直さない (CC-OS-03)。
 *
 * @implements spec/feature/shared-available-one-shot.md CC-OS-01 CC-OS-03 CC-OS-04
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT)
 */
export async function runAvailableText(prompt: string, options: {
  tier?: OneShotTier; timeoutMs?: number; signal?: AbortSignal;
  /** テスト用: キーの有無。 既定は別アカウントのキーの読み取り結果。 */
  keys?: SeparateAccountKeyPresence;
} = {}): Promise<ClaudeRunResult> {
  const startedAt = Date.now();
  const timeoutMs = options.timeoutMs ?? 120_000;
  if (!Number.isFinite(timeoutMs) || timeoutMs <= 0) throw new Error("invalid_one_shot_timeout");
  const signal = options.signal
    ? AbortSignal.any([options.signal, AbortSignal.timeout(timeoutMs)])
    : AbortSignal.timeout(timeoutMs);
  const failed = (stderr: string, extra: Partial<ClaudeRunResult> = {}): ClaudeRunResult =>
    ({ ok: false, stdout: "", stderr, exit_code: null, duration_ms: Date.now() - startedAt, ...extra });
  if (signal.aborted) return failed("one_shot_cancelled");
  const selected = separateAccountTextModel({ tier: options.tier ?? "high", keys: options.keys ?? separateAccountKeyPresence() });
  if (!selected) return failed(separateAccountUnconfiguredMessage("claude"), { separateAccountUnconfigured: true });
  try {
    if (selected.provider === "claude") {
      return await runClaude(prompt, { model: resolveModel(selected.role, "claude"), conversationOnly: true, signal, timeoutMs });
    }
    const result = await runTextCodex(prompt, { model: resolveModel(selected.role, "codex"), signal, timeoutMs, purpose: "available-text" });
    return { ...result, exit_code: result.ok ? 0 : null, duration_ms: Date.now() - startedAt };
  } catch (error) {
    return failed(error instanceof Error ? error.message : "one_shot_failed");
  }
}
