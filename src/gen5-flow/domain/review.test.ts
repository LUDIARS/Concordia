import { describe, expect, it } from "vitest";
import { gen5ReviewVerdictSummary, readGen5ReviewVerdict } from "./review.js";

describe("readGen5ReviewVerdict (CC-GEN5-DRIVE-06)", () => {
  it("Revisor の終局通知の先頭行から判定とリポジトリを読む", () => {
    const verdict = readGen5ReviewVerdict("revisor", "🔴 Revisor レビュー完了: MELPOT/ICEUnityProjects#12 はマージできません。\n詳細");
    expect(verdict).toMatchObject({ kind: "action_required", repository: "MELPOT/ICEUnityProjects", number: 12 });
    expect(gen5ReviewVerdictSummary(verdict!)).toBe("MELPOT/ICEUnityProjects#12: マージ不可 (要対応)");
  });

  it("revisor 以外の出所・終局でない文は null", () => {
    expect(readGen5ReviewVerdict("discord:1", "✅ Revisor レビュー完了: a/b#1 は Test OK で自動マージされました。")).toBeNull();
    expect(readGen5ReviewVerdict("revisor", "審査中です")).toBeNull();
  });
});
