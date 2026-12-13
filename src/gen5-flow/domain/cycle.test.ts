import { describe, expect, it } from "vitest";
import {
  decideGen5Transition, gen5CycleSummary, gen5StageSummary, parseGen5CycleSummary, parseGen5StageSummary,
} from "./cycle.js";

describe("decideGen5Transition (CC-GEN5-DRIVE-02)", () => {
  it("同じステップなら何も積まない", () => {
    expect(decideGen5Transition({ previousStep: 4, currentCycle: 1, nextStep: 4 })).toEqual({ stage: null, cycle: null });
  });

  it("初回の 1 は周回 1", () => {
    expect(decideGen5Transition({ previousStep: null, currentCycle: null, nextStep: 1 }))
      .toEqual({ stage: { from: null, to: 1 }, cycle: 1 });
  });

  it("周回が無いまま 1 以外が来ても周回は始まらない", () => {
    expect(decideGen5Transition({ previousStep: null, currentCycle: null, nextStep: 3 }))
      .toEqual({ stage: { from: null, to: 3 }, cycle: null });
  });

  it("8 の後の 1、 7 の後の 1 は周回 +1", () => {
    expect(decideGen5Transition({ previousStep: 8, currentCycle: 2, nextStep: 1 })).toEqual({ stage: { from: 8, to: 1 }, cycle: 3 });
    expect(decideGen5Transition({ previousStep: 7, currentCycle: 2, nextStep: 1 })).toEqual({ stage: { from: 7, to: 1 }, cycle: 3 });
  });

  it("途中 (2〜6) から 1 へ戻っても周回は数えない", () => {
    expect(decideGen5Transition({ previousStep: 5, currentCycle: 2, nextStep: 1 })).toEqual({ stage: { from: 5, to: 1 }, cycle: null });
  });
});

describe("段階と周回の summary", () => {
  it("書いた summary から読み戻せる", () => {
    expect(gen5StageSummary(7, 8)).toBe("7→8");
    expect(gen5StageSummary(null, 1)).toBe("なし→1");
    expect(parseGen5StageSummary(gen5StageSummary(7, 8))).toBe(8);
    expect(gen5CycleSummary(4, 8)).toBe("周回 4 を開始 (8→1)");
    expect(parseGen5CycleSummary(gen5CycleSummary(4, 8))).toBe(4);
  });

  it("読めないものは null", () => {
    expect(parseGen5StageSummary("x")).toBeNull();
    expect(parseGen5CycleSummary("周回 0 を開始")).toBeNull();
    expect(parseGen5CycleSummary("周回 a")).toBeNull();
  });
});
