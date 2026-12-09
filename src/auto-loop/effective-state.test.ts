/**
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §12 (D9)
 * オートループの実効値 (OFF) と、 止まっている理由の重ね方を確かめる。
 */
import { describe, expect, it } from "vitest";
import { AUTO_LOOP_STOP_TEXT, autoLoopEffectiveState, budgetStopReason } from "./effective-state.js";

const OK = { kind: "verdict" as const, verdict: { ok: true as const } };
const refused = (reason: "stopped" | "required_limit_missing" | "self_tier" | "org_tier" | "uncountable") =>
  ({ kind: "verdict" as const, verdict: { ok: false as const, reason, tierKey: null, period: null } });

describe("autoLoopEffectiveState", () => {
  it("is OFF with the route reason while unattended patrol is refused on the personal contract", () => {
    const state = autoLoopEffectiveState({ schedulerRunning: false, personalContractRefusal: "refused", budget: OK });
    expect(state).toEqual({
      running: false,
      reasons: [{ code: "separate_account_route_missing", text: AUTO_LOOP_STOP_TEXT.separate_account_route_missing }],
    });
  });

  it("stacks the budget reason on top of the route reason", () => {
    const state = autoLoopEffectiveState({ schedulerRunning: false, personalContractRefusal: "refused", budget: refused("stopped") });
    expect(state.reasons.map((reason) => reason.code)).toEqual(["separate_account_route_missing", "org_budget_stopped"]);
  });

  it("is OFF for a budget reason alone even when the scheduler runs", () => {
    const state = autoLoopEffectiveState({ schedulerRunning: true, personalContractRefusal: null, budget: refused("self_tier") });
    expect(state).toMatchObject({ running: false, reasons: [{ code: "org_budget_exhausted" }] });
  });

  it("is ON only when the scheduler runs and nothing stops it", () => {
    expect(autoLoopEffectiveState({ schedulerRunning: true, personalContractRefusal: null, budget: OK })).toEqual({ running: true, reasons: [] });
    expect(autoLoopEffectiveState({ schedulerRunning: false, personalContractRefusal: null, budget: OK }))
      .toMatchObject({ running: false, reasons: [{ code: "scheduler_not_running" }] });
  });

  it("never puts amounts in the reason texts", () => {
    for (const text of Object.values(AUTO_LOOP_STOP_TEXT)) expect(text).not.toMatch(/[0-9$%]/);
  });
});

describe("budgetStopReason", () => {
  it("maps each budget verdict to one stop reason", () => {
    expect(budgetStopReason(OK)).toBeNull();
    expect(budgetStopReason({ kind: "unavailable" })).toBe("org_budget_unavailable");
    expect(budgetStopReason(refused("stopped"))).toBe("org_budget_stopped");
    expect(budgetStopReason(refused("required_limit_missing"))).toBe("org_budget_required_limit_missing");
    expect(budgetStopReason(refused("uncountable"))).toBe("org_budget_unavailable");
    expect(budgetStopReason(refused("org_tier"))).toBe("org_budget_exhausted");
    expect(budgetStopReason(refused("self_tier"))).toBe("org_budget_exhausted");
  });
});
