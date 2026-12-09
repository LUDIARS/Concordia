import { describe, expect, it } from "vitest";
import { OWNER_CLAUDE_LIMIT_PROVIDER, parseOwnerClaudeSnapshot } from "./claude-owner-statusline.js";
import { latestWeeklyQuotas } from "./weekly-quota.js";

const now = 2000;
const snapshot = { version: 1, receivedAtSec: 1900,
  fiveHour: { usedPct: 0, resetAt: 2500 }, sevenDay: { usedPct: 42, resetAt: 9000 } };
describe("owner Claude statusLine", () => {
  it("preserves real zero and observation time", () => {
    expect(parseOwnerClaudeSnapshot(snapshot, now)).toMatchObject({ provider: OWNER_CLAUDE_LIMIT_PROVIDER,
      ts: 1900, plan: null, used_5h_pct: 0, used_weekly_pct: 42 });
  });
  it("rejects stale, future, invalid and expired windows", () => {
    expect(parseOwnerClaudeSnapshot({ ...snapshot, receivedAtSec: 100 }, now)).toBeNull();
    expect(parseOwnerClaudeSnapshot({ ...snapshot, receivedAtSec: now + 1 }, now)).toBeNull();
    expect(parseOwnerClaudeSnapshot({ ...snapshot, fiveHour: { usedPct: -1, resetAt: 9000 }, sevenDay: { usedPct: 42, resetAt: now } }, now)).toBeNull();
    expect(parseOwnerClaudeSnapshot({ ...snapshot, fiveHour: null }, now)?.used_5h_pct).toBeNull();
  });
  it("does not expose either old or new saved rows without explicit current owner observation", () => {
    const current = parseOwnerClaudeSnapshot(snapshot, now)!;
    const old = { ...current, provider: "claude-code", plan: "max", used_weekly_pct: 99 };
    expect(latestWeeklyQuotas([old, current], null, now)[1].remainWeeklyPct).toBeNull();
    expect(latestWeeklyQuotas([old], null, now, current)[1]).toMatchObject({
      provider: "claude-code", remainWeeklyPct: 58, sampledAt: 1900, plan: null });
  });
});
