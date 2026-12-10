/**
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1・§12 (D9)
 * 「Cc 自身」の枠で起動を始められるかの判定を、 実の DB (一時の SQLite) の保存の口で確かめる。
 */
import { describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { budgetLimit } from "./budget-amount.js";
import { selfLaunchVerdict } from "./self-launch-check.js";
import { PortOrgBudgetStore } from "./port-org-budget-store.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");

function setup() {
  const { port } = makeTestDbPort();
  return { store: new PortOrgBudgetStore({ db: port, keyring: null }), config: new OrgBudgetConfigRepo(port) };
}

describe("selfLaunchVerdict", () => {
  it("refuses with required_limit_missing while the organization tier has no limit", async () => {
    const { store } = setup();
    const verdict = await selfLaunchVerdict(store, { nowMs: NOW, vendor: "anthropic" });
    expect(verdict).toMatchObject({ ok: false, reason: "required_limit_missing" });
  });

  it("passes once the organization tier is set, and refuses while the stop switch is on", async () => {
    const { store, config } = setup();
    await config.putOrg(orgConfig({ month: budgetLimit(100, null) }), NOW);
    expect(await selfLaunchVerdict(store, { nowMs: NOW, vendor: "anthropic" })).toEqual({ ok: true });
    await store.setStopped({ nowMs: NOW, stopped: true, reason: "test" });
    expect(await selfLaunchVerdict(store, { nowMs: NOW, vendor: "anthropic" })).toMatchObject({ ok: false, reason: "stopped" });
  });

  it("refuses with self_tier when the self tier has no room left today", async () => {
    const { store, config } = setup();
    await config.putOrg(orgConfig({ month: budgetLimit(100, null) }), NOW);
    await config.putSelf({ day: budgetLimit(0, null), month: budgetLimit(10, null) }, NOW);
    expect(await selfLaunchVerdict(store, { nowMs: NOW, vendor: "anthropic" })).toMatchObject({ ok: false, reason: "self_tier" });
  });
});
