/**
 * 保留中の入力の保存期間を env から読む adapter。
 *
 * `CONCORDIA_HELD_INPUT_TTL_HOURS` (正の数、 時間)。 未設定・読めない値は既定の 24 時間。
 * 上限は 7 日 (それより長い指定は 7 日に丸める)。 本文を持つ期間を延ばしすぎないため。
 *
 * @implements spec/feature/conversation-hold.md §保存期間
 */

import { DEFAULT_HELD_INPUT_TTL_MS } from "./held-input-store.js";

export const HELD_INPUT_TTL_ENV = "CONCORDIA_HELD_INPUT_TTL_HOURS";
const HOUR_MS = 60 * 60 * 1000;
export const MAX_HELD_INPUT_TTL_MS = 7 * 24 * HOUR_MS;

export function loadHeldInputTtlMs(
  env: Record<string, string | undefined>,
  log?: { warn: (message: string) => void },
): number {
  const raw = env[HELD_INPUT_TTL_ENV]?.trim();
  if (!raw) return DEFAULT_HELD_INPUT_TTL_MS;
  const hours = Number(raw);
  if (!Number.isFinite(hours) || hours <= 0) {
    log?.warn(`${HELD_INPUT_TTL_ENV}=${raw} is not a positive number; using 24 hours`);
    return DEFAULT_HELD_INPUT_TTL_MS;
  }
  return Math.min(Math.round(hours * HOUR_MS), MAX_HELD_INPUT_TTL_MS);
}
