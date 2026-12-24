import { describe, expect, it } from "vitest";
import {
  decidePersonalContractRoute,
  PERSONAL_CONTRACT_REFUSED,
  personalContractDelegationGate,
  personalContractLaunchRefusal,
  PERSONAL_PRODUCT_LAUNCHES,
  personalQuotaRoutingAllowed,
  SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED,
  type LaunchOrigin,
} from "./launch-origin.js";
import { TENDENTIA_GROK_CALL_NAMES } from "./tendentia-grok.js";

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
  it("一覧は Gen5 の Calliope と実装のセッション、 Tendentia の Grok の委託", () => {
    expect(PERSONAL_PRODUCT_LAUNCHES).toEqual(["gen5-calliope", "gen5-implement", "tendentia-grok"]);
  });

  it("委託で通る個人プロダクトは tendentia-grok の 8 つの委託名だけ (K.M. さん 2026-12-25)", () => {
    expect([...TENDENTIA_GROK_CALL_NAMES]).toEqual([
      "grok-trend-daily", "grok-trend-audience-daily", "grok-trend-calendar", "grok-trend-profile-words",
      "grok-trend-cause-samples", "grok-trend-context", "grok-trend-population", "grok-trend-miss-review",
    ]);
    const gate = (personal_product: string | null | undefined, call_name: string | undefined, origin: LaunchOrigin | undefined = "self-automation") =>
      personalContractDelegationGate({ origin, personal_product, call_name });
    for (const callName of TENDENTIA_GROK_CALL_NAMES) {
      expect(gate("tendentia-grok", callName)).toBeNull();
      // 名乗りが無い・違う・他人起点・起点の未指定は断る。
      for (const product of [null, undefined, "gen5-calliope", "gen5-implement", "tendentia", ""]) {
        expect(gate(product, callName)).toContain(PERSONAL_CONTRACT_REFUSED);
      }
      expect(gate("tendentia-grok", callName, "other")).toContain(PERSONAL_CONTRACT_REFUSED);
      expect(personalContractDelegationGate({ personal_product: "tendentia-grok", call_name: callName })).toContain(PERSONAL_CONTRACT_REFUSED);
    }
    for (const callName of ["grok-knowledge-article", "grok-knowledge-research", "codex-implement", "sol", "grok-trend-daily2", "", undefined]) {
      expect(gate("tendentia-grok", callName)).toContain(PERSONAL_CONTRACT_REFUSED);
    }
  });

  it("Gen5 の名前は、これまでどおり委託では通らない", () => {
    for (const product of ["gen5-calliope", "gen5-implement"]) {
      for (const callName of ["sol", "codex-implement", "grok-trend-daily"]) {
        expect(personalContractDelegationGate({ origin: "self-automation", personal_product: product, call_name: callName }))
          .toContain(PERSONAL_CONTRACT_REFUSED);
      }
    }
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
