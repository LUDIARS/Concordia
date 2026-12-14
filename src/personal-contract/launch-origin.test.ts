import { describe, expect, it } from "vitest";
import {
  decidePersonalContractRoute,
  PERSONAL_CONTRACT_REFUSED,
  personalContractDelegationGate,
  personalContractLaunchRefusal,
  PERSONAL_PRODUCT_LAUNCHES,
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

describe("個人プロダクト (neco 決定 2026-12-13)", () => {
  it("一覧は Gen5 の Calliope と実装のセッション", () => {
    expect(PERSONAL_PRODUCT_LAUNCHES).toEqual(["gen5-calliope", "gen5-implement"]);
  });

  it("self-automation でも個人プロダクトなら個人契約で動かし、 別アカウントより先に選ぶ", () => {
    expect(decidePersonalContractRoute({ origin: "self-automation", separateAccountRoute: false, personalProduct: "gen5-calliope" }))
      .toEqual({ route: "personal" });
    expect(decidePersonalContractRoute({ origin: "self-automation", separateAccountRoute: true, personalProduct: "gen5-calliope" }))
      .toEqual({ route: "personal" });
  });

  it("他人起点 (other) と起点の未指定は個人プロダクトでも断る", () => {
    expect(decidePersonalContractRoute({ origin: "other", separateAccountRoute: false, personalProduct: "gen5-calliope" }))
      .toMatchObject({ route: "refused" });
    expect(decidePersonalContractRoute({ origin: undefined, separateAccountRoute: false, personalProduct: "gen5-calliope" }))
      .toMatchObject({ route: "refused" });
  });

  it("一覧に無い名前は従来どおり断る", () => {
    expect(decidePersonalContractRoute({ origin: "self-automation", separateAccountRoute: false, personalProduct: "auto-loop" }))
      .toMatchObject({ route: "refused" });
    expect(decidePersonalContractRoute({ origin: "self-automation", separateAccountRoute: false, personalProduct: null }))
      .toMatchObject({ route: "refused" });
  });

  it("個人ログインでしか起動できない呼び出し側は、名乗りが無ければ従来どおり断る", () => {
    expect(personalContractLaunchRefusal("self-automation")).toContain(PERSONAL_CONTRACT_REFUSED);
  });

  it("セッションの起動も名乗りを判定に渡す: 一覧にある名前だけ通す", () => {
    expect(personalContractLaunchRefusal("self-automation", "gen5-calliope")).toBeNull();
    expect(personalContractLaunchRefusal("self-automation", "gen5-implement")).toBeNull();
    expect(personalContractLaunchRefusal("self-automation", "auto-loop")).toContain(PERSONAL_CONTRACT_REFUSED);
    expect(personalContractLaunchRefusal("other", "gen5-implement")).toContain(PERSONAL_CONTRACT_REFUSED);
    expect(personalContractLaunchRefusal("other", "gen5-calliope")).toContain(PERSONAL_CONTRACT_REFUSED);
  });
});
