import { describe, expect, it } from "vitest";
import { budgetDayRange, budgetMonthRange, budgetPeriodKeys, refusalBucketStartMs } from "./budget-period.js";

const at = (iso: string): number => Date.parse(iso);

describe("budgetPeriodKeys (日本時間で区切る)", () => {
  it("UTC 14:59 は日本時間の同じ日、 15:00 は翌日", () => {
    expect(budgetPeriodKeys(at("2026-12-09T14:59:59.999Z"))).toEqual({ day: "2026-12-09", month: "2026-12" });
    expect(budgetPeriodKeys(at("2026-12-09T15:00:00.000Z"))).toEqual({ day: "2026-12-10", month: "2026-12" });
  });

  it("月末の UTC 15:00 で日本時間の翌月に入る (年もまたぐ)", () => {
    expect(budgetPeriodKeys(at("2026-11-30T14:59:59.999Z")).month).toBe("2026-11");
    expect(budgetPeriodKeys(at("2026-11-30T15:00:00.000Z"))).toEqual({ day: "2026-12-01", month: "2026-12" });
    expect(budgetPeriodKeys(at("2026-12-31T15:00:00.000Z"))).toEqual({ day: "2027-01-01", month: "2027-01" });
  });

  it("うるう日", () => {
    expect(budgetPeriodKeys(at("2028-02-28T15:00:00.000Z")).day).toBe("2028-02-29");
  });

  it("有限でない時刻は受けない", () => {
    expect(() => budgetPeriodKeys(Number.NaN)).toThrow(RangeError);
  });
});

describe("budgetDayRange / budgetMonthRange", () => {
  it("日は日本時間の 0 時から 24 時間", () => {
    const range = budgetDayRange(at("2026-12-09T20:00:00.000Z"));
    expect(new Date(range.startMs).toISOString()).toBe("2026-12-09T15:00:00.000Z");
    expect(new Date(range.endMs).toISOString()).toBe("2026-12-10T15:00:00.000Z");
  });

  it("境目ちょうどの時刻は新しい日に入る", () => {
    const boundary = at("2026-12-09T15:00:00.000Z");
    expect(budgetDayRange(boundary).startMs).toBe(boundary);
    expect(budgetDayRange(boundary - 1).endMs).toBe(boundary);
  });

  it("月は日本時間の 1 日 0 時から翌月 1 日 0 時の前まで", () => {
    const range = budgetMonthRange(at("2026-12-31T16:00:00.000Z"));
    expect(new Date(range.startMs).toISOString()).toBe("2026-12-31T15:00:00.000Z");
    expect(new Date(range.endMs).toISOString()).toBe("2027-01-31T15:00:00.000Z");
    const feb = budgetMonthRange(at("2027-02-10T00:00:00.000Z"));
    expect(new Date(feb.startMs).toISOString()).toBe("2027-01-31T15:00:00.000Z");
    expect(new Date(feb.endMs).toISOString()).toBe("2027-02-28T15:00:00.000Z");
  });
});

describe("refusalBucketStartMs", () => {
  it("1 時間の枠の始まり", () => {
    expect(new Date(refusalBucketStartMs(at("2026-12-09T03:59:59.999Z"))).toISOString()).toBe("2026-12-09T03:00:00.000Z");
    expect(refusalBucketStartMs(at("2026-12-09T04:00:00.000Z"))).toBe(at("2026-12-09T04:00:00.000Z"));
  });
});
