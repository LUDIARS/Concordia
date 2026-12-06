import { describe, expect, it } from "vitest";
import { consultModelForRole } from "./consult-model.js";

describe("consultModelForRole", () => {
  it("デザイナー・サウンドは Astra", () => {
    for (const role of ["デザイナー", "UI デザイナー", "サウンドクリエイター", "コンポーザー", "Sound designer", "アートディレクター"]) {
      expect(consultModelForRole(role)).toBe("astra");
    }
  });

  it("Opus 解禁: エンジニア・企画・不明・未入力は Opus", () => {
    for (const role of ["エンジニア", "プログラマー", "企画", "プランナー", "学生", "", null, undefined]) {
      expect(consultModelForRole(role)).toBe("opus");
    }
  });
});
