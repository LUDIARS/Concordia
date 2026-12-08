import { describe, expect, it } from "vitest";
import { orgKeyPrice } from "../cost/price-table.js";
import { actualCallCostMicroUsd, emptyOrgKeyCallUsage, isReservationExpired, settleExpiredReservation, settleReservation } from "./budget-settlement.js";

const opus55 = orgKeyPrice("anthropic", "claude-opus-5-5")!;

describe("actualCallCostMicroUsd", () => {
  it("トークンの種類ごとの単価と検索の料金を足す", () => {
    const usage = { ...emptyOrgKeyCallUsage(), inputTokens: 1000, cacheReadTokens: 10_000, cacheWrite5mTokens: 2000, cacheWrite1hTokens: 1000, outputTokens: 500, webSearchRequests: 2, webFetchRequests: 3 };
    // 1000×4 + 10000×0.4 + 2000×5 + 1000×8 + 500×20 + 2×10000 = 4000+4000+10000+8000+10000+20000
    expect(actualCallCostMicroUsd(opus55, usage)).toBe(56_000);
  });

  it("単価が無い・値が壊れている・検索の料金が分からないなら null", () => {
    expect(actualCallCostMicroUsd(null, emptyOrgKeyCallUsage())).toBeNull();
    expect(actualCallCostMicroUsd(opus55, { ...emptyOrgKeyCallUsage(), outputTokens: -1 })).toBeNull();
    expect(actualCallCostMicroUsd({ ...opus55, webSearchUsdPerCall: null }, { ...emptyOrgKeyCallUsage(), webSearchRequests: 1 })).toBeNull();
  });

  it("端数は切り上げる (少なく数えない)", () => {
    expect(actualCallCostMicroUsd({ ...opus55, inputPerMtok: 0.25 }, { ...emptyOrgKeyCallUsage(), inputTokens: 1 })).toBe(1);
  });
});

describe("settleReservation", () => {
  it("実額があれば実額。 回数は予約の分", () => {
    expect(settleReservation({ microUsd: 5000, turns: 1 }, 1200)).toEqual({ amount: { microUsd: 1200, turns: 1 }, estimated: false });
  });

  it("実額が見積もりを上回っても実額で残す", () => {
    expect(settleReservation({ microUsd: 100, turns: 0 }, 150).amount.microUsd).toBe(150);
  });

  it("実額が分からなければ見積もり額で estimated", () => {
    expect(settleReservation({ microUsd: 5000, turns: 1 }, null)).toEqual({ amount: { microUsd: 5000, turns: 1 }, estimated: true });
    expect(settleExpiredReservation({ microUsd: 7, turns: 0 })).toEqual({ amount: { microUsd: 7, turns: 0 }, estimated: true });
  });

  it("壊れた実額は受けない", () => {
    expect(() => settleReservation({ microUsd: 1, turns: 0 }, -1)).toThrow(RangeError);
  });

  it("期限ちょうどで期限切れ", () => {
    expect(isReservationExpired(1000, 999)).toBe(false);
    expect(isReservationExpired(1000, 1000)).toBe(true);
  });
});
