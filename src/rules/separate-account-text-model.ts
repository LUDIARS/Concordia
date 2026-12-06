/**
 * 文章生成のワンショットの実行先を、 別アカウントのキーの有無だけで決める (純関数)。
 *
 * - 両方のキーがあれば tier 表の先頭 (Claude)、 片方だけならその provider。 どちらも無ければ null (起動しない)。
 * - 個人契約の残量・使用率は使わない (別アカウント方針: 個人契約の使用率を判断材料にしない)。
 *
 * tier 表は共有ライブラリ (Lapilli) の availability の表と同じ並び・同じ役割名。
 *
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT)
 */
import type { OneShotProvider, OneShotTier } from "@ludiars/one-shot";

export interface SeparateAccountKeyPresence {
  anthropic: boolean;
  openai: boolean;
}

type Role = "opus" | "sonnet" | "haiku" | "astra" | "sol" | "luna";

const TIERS: Readonly<Record<OneShotTier, readonly { provider: OneShotProvider; role: Role }[]>> = Object.freeze({
  ultra: [{ provider: "claude", role: "opus" }, { provider: "codex", role: "astra" }],
  high: [{ provider: "claude", role: "sonnet" }, { provider: "codex", role: "sol" }],
  medium: [{ provider: "claude", role: "haiku" }, { provider: "codex", role: "luna" }],
  low: [{ provider: "claude", role: "haiku" }, { provider: "codex", role: "luna" }],
});

export function separateAccountTextModel(input: {
  tier: OneShotTier;
  keys: SeparateAccountKeyPresence;
}): { provider: OneShotProvider; role: Role } | null {
  const candidates = TIERS[input.tier];
  if (!candidates) throw new Error("invalid_one_shot_tier");
  return candidates.find((c) => (c.provider === "claude" ? input.keys.anthropic : input.keys.openai)) ?? null;
}
