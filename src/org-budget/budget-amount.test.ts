import { describe, expect, it } from "vitest";
import { addAmounts, budgetLimit, fitsWithin, isValidLimitValue, microUsdToUsd, subtractAmounts, usdToMicroUsd } from "./budget-amount.js";

describe("budget-amount", () => {
  it("USD と micro-USD の変換 (四捨五入で誤差を出さない)", () => {
    expect(usdToMicroUsd(0.1) + usdToMicroUsd(0.2)).toBe(usdToMicroUsd(0.3));
    expect(usdToMicroUsd(5)).toBe(5_000_000);
    expect(microUsdToUsd(1_500_000)).toBe(1.5);
    expect(() => usdToMicroUsd(-1)).toThrow(RangeError);
    expect(() => usdToMicroUsd(Number.POSITIVE_INFINITY)).toThrow(RangeError);
  });

  it("上限を作る", () => {
    expect(budgetLimit(1, 10)).toEqual({ microUsd: 1_000_000, turns: 10 });
    expect(budgetLimit(null, null)).toEqual({ microUsd: null, turns: null });
  });

  it("足し引き", () => {
    expect(addAmounts({ microUsd: 1, turns: 1 }, { microUsd: 2, turns: 0 })).toEqual({ microUsd: 3, turns: 1 });
    expect(subtractAmounts({ microUsd: 5, turns: 2 }, { microUsd: 2, turns: 1 })).toEqual({ microUsd: 3, turns: 1 });
  });

  it("上限ちょうどは通し、 1 でも超えたら通さない。 上限の無い単位は見ない", () => {
    const limit = { microUsd: 100, turns: 2 };
    expect(fitsWithin({ microUsd: 60, turns: 1 }, { microUsd: 40, turns: 1 }, limit)).toBe(true);
    expect(fitsWithin({ microUsd: 60, turns: 1 }, { microUsd: 41, turns: 0 }, limit)).toBe(false);
    expect(fitsWithin({ microUsd: 0, turns: 2 }, { microUsd: 0, turns: 1 }, limit)).toBe(false);
    expect(fitsWithin({ microUsd: 10 ** 12, turns: 10 ** 6 }, { microUsd: 1, turns: 1 }, { microUsd: null, turns: null })).toBe(true);
  });

  it("上限の値の検査", () => {
    expect(isValidLimitValue(null)).toBe(true);
    expect(isValidLimitValue(0)).toBe(true);
    expect(isValidLimitValue(-1)).toBe(false);
    expect(isValidLimitValue(1.5)).toBe(false);
  });
});
