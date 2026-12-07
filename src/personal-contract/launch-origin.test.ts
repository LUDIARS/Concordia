import { describe, expect, it } from "vitest";
import {
  decidePersonalContractRoute,
  PERSONAL_CONTRACT_REFUSED,
  personalContractDelegationGate,
  personalContractLaunchRefusal,
  personalQuotaRoutingAllowed,
  SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED,
} from "./launch-origin.js";

describe("decidePersonalContractRoute (設計 v0.4 §6 の起点)", () => {
  it("持ち主本人の直接の操作 (self) は個人契約で動かす", () => {
    expect(decidePersonalContractRoute({ origin: "self", separateAccountRoute: false })).toEqual({ route: "personal" });
    expect(decidePersonalContractRoute({ origin: "self", separateAccountRoute: true })).toEqual({ route: "personal" });
  });

  it("無人 (self-automation)・他人起点 (other)・不明は、別アカウントの経路が無ければ断る", () => {
    for (const origin of ["self-automation", "other", undefined, null] as const) {
      const decision = decidePersonalContractRoute({ origin, separateAccountRoute: false });
      expect(decision.route).toBe("refused");
      expect(decision.route === "refused" ? decision.reason : "").toContain(PERSONAL_CONTRACT_REFUSED);
    }
  });

  it("別アカウントの経路が配線されていれば、self 以外は別アカウントへ回す (個人ログインへは落とさない)", () => {
    expect(decidePersonalContractRoute({ origin: "other", separateAccountRoute: true })).toEqual({ route: "separate-account" });
    expect(decidePersonalContractRoute({ origin: "self-automation", separateAccountRoute: true }))
      .toEqual({ route: "separate-account" });
  });
});

describe("personalContractLaunchRefusal (個人ログインでしか起動できない呼び出し側)", () => {
  it("T9a の時点では別アカウントの対話セッションの経路は未配線", () => {
    expect(SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED).toBe(false);
  });

  it("self だけ通し、それ以外は理由を返す", () => {
    expect(personalContractLaunchRefusal("self")).toBeNull();
    expect(personalContractLaunchRefusal("self-automation")).toContain("origin=self-automation");
    expect(personalContractLaunchRefusal("other")).toContain("origin=other");
    expect(personalContractLaunchRefusal(undefined)).toContain("origin=other");
  });

  it("委託の判定は起点の未指定を他人起点として断る (fail-closed)", () => {
    expect(personalContractDelegationGate({ origin: "self" })).toBeNull();
    expect(personalContractDelegationGate({})).toContain(PERSONAL_CONTRACT_REFUSED);
  });
});

describe("personalQuotaRoutingAllowed (neco 決定 2026-12-06)", () => {
  it("個人契約の残量での振り分けは持ち主本人の作業だけ", () => {
    expect(personalQuotaRoutingAllowed("self")).toBe(true);
    expect(personalQuotaRoutingAllowed("self-automation")).toBe(false);
    expect(personalQuotaRoutingAllowed("other")).toBe(false);
    expect(personalQuotaRoutingAllowed(undefined)).toBe(false);
  });
});
