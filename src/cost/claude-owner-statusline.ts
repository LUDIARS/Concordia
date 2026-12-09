import { open } from "node:fs/promises";
import { isAbsolute } from "node:path";
import type { CostLimitSampleInput } from "../db/cost-limit-samples-repo.js";

// Distinguish the new official source from the retired claude-code DB rows forever.
export const OWNER_CLAUDE_LIMIT_PROVIDER = "claude-owner-statusline-v1";
export const OWNER_CLAUDE_MAX_AGE_SEC = 30 * 60;
export function ownerClaudePath(env: NodeJS.ProcessEnv = process.env): string | null {
  const path = env.CONCORDIA_OWNER_CLAUDE_STATUSLINE_FILE?.trim();
  const tokenPath = env.CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE?.trim();
  return path && isAbsolute(path) && tokenPath && isAbsolute(tokenPath) ? path : null;
}
function record(value: unknown): Record<string, unknown> | null {
  return value !== null && typeof value === "object" && !Array.isArray(value)
    ? value as Record<string, unknown> : null;
}
function windowOf(value: unknown, now: number): { usedPct: number; resetAt: number } | null {
  const row = record(value);
  const pct = row?.usedPct;
  const reset = row?.resetAt;
  return typeof pct === "number" && Number.isFinite(pct) && pct >= 0 && pct <= 100 &&
    typeof reset === "number" && Number.isSafeInteger(reset) && reset > now
    ? { usedPct: pct, resetAt: reset } : null;
}
export function parseOwnerClaudeSnapshot(value: unknown, now: number): CostLimitSampleInput | null {
  const row = record(value);
  const ts = row?.receivedAtSec;
  if (row?.version !== 1 || typeof ts !== "number" || !Number.isSafeInteger(ts) ||
      ts <= 0 || ts > now || now - ts > OWNER_CLAUDE_MAX_AGE_SEC) return null;
  const five = windowOf(row.fiveHour, now);
  const week = windowOf(row.sevenDay, now);
  if (!five && !week) return null;
  return { ts, provider: OWNER_CLAUDE_LIMIT_PROVIDER, plan: null,
    used_5h_pct: five?.usedPct ?? null, reset_5h_at: five?.resetAt ?? null,
    used_weekly_pct: week?.usedPct ?? null, reset_weekly_at: week?.resetAt ?? null };
}
export async function readOwnerClaudeLimitSample(now: number): Promise<CostLimitSampleInput | null> {
  const path = ownerClaudePath();
  if (!path) return null;
  try {
    const fd = await open(path, "r");
    try {
      const info = await fd.stat();
      if (!info.isFile() || info.size > 4096 || (process.platform !== "win32" &&
          ((info.mode & 0o077) !== 0 || info.uid !== process.getuid?.()))) return null;
      const text = await fd.readFile("utf8");
      if (Buffer.byteLength(text) > 4096) return null;
      return parseOwnerClaudeSnapshot(JSON.parse(text), now);
    } finally { await fd.close(); }
  } catch { return null; }
}
