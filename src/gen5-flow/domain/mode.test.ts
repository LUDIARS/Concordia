import { describe, expect, it } from "vitest";
import { PERSONAL_PRODUCT_LAUNCHES } from "../../personal-contract/launch-origin.js";
import { GEN5_DEFAULT_MODE, GEN5_IMPLEMENT_PERSONAL_PRODUCT, gen5CalliopePersonalProduct, gen5ImplementPersonalProduct, parseGen5Mode } from "./mode.js";

describe("Gen5 の運用モード (neco 2026-12-13)", () => {
  it("既定は組織モード (今までの経路を変えない)", () => {
    expect(GEN5_DEFAULT_MODE).toBe("org");
    expect(parseGen5Mode(undefined)).toBe("org");
    expect(parseGen5Mode("  ")).toBe("org");
  });

  it("solo と org を読み、 それ以外は起動を止める", () => {
    expect(parseGen5Mode("solo")).toBe("solo");
    expect(parseGen5Mode(" ORG ")).toBe("org");
    expect(() => parseGen5Mode("personal")).toThrow(/CONCORDIA_GEN5_MODE/);
  });

  it("ソロモードだけ T9a の個人プロダクトを名乗る", () => {
    expect(gen5CalliopePersonalProduct("solo")).toBe("gen5-calliope");
    expect(PERSONAL_PRODUCT_LAUNCHES).toContain(gen5CalliopePersonalProduct("solo"));
    expect(gen5CalliopePersonalProduct("org")).toBeNull();
  });

  it("実装のセッション (D28) もソロモードだけ名乗り、 その名前は個人プロダクトの一覧にある (neco 2026-12-14)", () => {
    expect(gen5ImplementPersonalProduct("solo")).toBe(GEN5_IMPLEMENT_PERSONAL_PRODUCT);
    expect(gen5ImplementPersonalProduct("org")).toBeNull();
    expect(PERSONAL_PRODUCT_LAUNCHES as readonly string[]).toContain(GEN5_IMPLEMENT_PERSONAL_PRODUCT);
  });
});
