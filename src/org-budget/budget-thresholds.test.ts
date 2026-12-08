import { describe, expect, it } from "vitest";
import { ownerBudgetNoticeText, reachedThresholds } from "./budget-thresholds.js";

describe("reachedThresholds", () => {
  const thresholds = [0.8, 1];

  it("80% と 100% に達したら、 まだ知らせていないものを返す", () => {
    expect(reachedThresholds({ limitMicroUsd: 100, afterMicroUsd: 79, thresholds, alreadyNotified: [] })).toEqual([]);
    expect(reachedThresholds({ limitMicroUsd: 100, afterMicroUsd: 80, thresholds, alreadyNotified: [] })).toEqual([0.8]);
    expect(reachedThresholds({ limitMicroUsd: 100, afterMicroUsd: 120, thresholds, alreadyNotified: [] })).toEqual([0.8, 1]);
    expect(reachedThresholds({ limitMicroUsd: 100, afterMicroUsd: 100, thresholds, alreadyNotified: [0.8] })).toEqual([1]);
    expect(reachedThresholds({ limitMicroUsd: 100, afterMicroUsd: 100, thresholds, alreadyNotified: [0.8, 1] })).toEqual([]);
  });

  it("上限が無い・0 なら知らせない", () => {
    expect(reachedThresholds({ limitMicroUsd: null, afterMicroUsd: 10, thresholds, alreadyNotified: [] })).toEqual([]);
    expect(reachedThresholds({ limitMicroUsd: 0, afterMicroUsd: 10, thresholds, alreadyNotified: [] })).toEqual([]);
  });
});

describe("ownerBudgetNoticeText", () => {
  it("金額・割合を出さない", () => {
    expect(ownerBudgetNoticeText({ scopeName: "子会社A", threshold: 0.8 })).toBe("子会社Aの相談の予算が上限に近づきました。WebUI で確かめてください。");
    expect(ownerBudgetNoticeText({ scopeName: "組織", threshold: 1 })).toBe("組織の相談の予算が上限に達しました。WebUI で確かめてください。");
    expect(ownerBudgetNoticeText({ scopeName: "子会社A", threshold: 0.8 })).not.toMatch(/[0-9%]/);
  });
});
