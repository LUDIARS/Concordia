import { describe, expect, it } from "vitest";
import { checkSelfInferenceCaller, DEFAULT_ONE_SHOT_PURPOSE, selfCaller } from "./one-shot-caller.js";

describe("checkSelfInferenceCaller (CC-OKB-INV-11)", () => {
  it("Cc 自身と目的の名前だけを名乗る呼び出し元を通す", () => {
    expect(checkSelfInferenceCaller({ kind: "cc-self", purpose: "patrol" })).toEqual({ ok: true, caller: { kind: "cc-self", purpose: "patrol" } });
    expect(checkSelfInferenceCaller(selfCaller())).toEqual({ ok: true, caller: { kind: "cc-self", purpose: DEFAULT_ONE_SHOT_PURPOSE } });
  });

  it("依頼者・人・セッションを持ち込む呼び出し元は断る (依頼者の依頼を代行させない)", () => {
    for (const extra of [{ requester: "x" }, { personId: "p1" }, { sessionId: "s1" }, { companyId: "sub1" }]) {
      const result = checkSelfInferenceCaller({ kind: "cc-self", purpose: "rules", ...extra });
      expect(result).toMatchObject({ ok: false, reason: "not_self_inference" });
    }
  });

  it("Cc 自身でない種類・形の崩れた目的・呼び出し元なしは断る", () => {
    expect(checkSelfInferenceCaller({ kind: "consult", purpose: "rules" })).toMatchObject({ ok: false, detail: "caller_not_cc_self" });
    expect(checkSelfInferenceCaller({ kind: "cc-self", purpose: "discord:123456789012345678 さん" })).toMatchObject({ ok: false, detail: "purpose_malformed" });
    expect(checkSelfInferenceCaller({ kind: "cc-self", purpose: "" })).toMatchObject({ ok: false, detail: "purpose_malformed" });
    expect(checkSelfInferenceCaller(null)).toMatchObject({ ok: false, detail: "caller_missing" });
    expect(checkSelfInferenceCaller([])).toMatchObject({ ok: false, detail: "caller_missing" });
  });
});
