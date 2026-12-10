import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { budgetLimit, NO_LIMIT } from "../org-budget/budget-amount.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { OrgBudgetConfigRepo } from "./org-budget-config-repo.js";

describe("OrgBudgetConfigRepo", () => {
  it("組織の段を書いて読む (ベンダーごと)", async () => {
    const repo = new OrgBudgetConfigRepo(testDbPort(makeTestDb()));
    expect(await repo.getOrg("anthropic")).toBeNull();
    const org = orgConfig({ day: budgetLimit(10, 100), month: budgetLimit(100, null), reserveMicroUsd: 20_000_000 });
    await repo.putOrg(org, 1);
    expect(await repo.getOrg("anthropic")).toEqual(org);
    expect(await repo.getOrg("openai")).toBeNull();
  });

  it("会社の段: 未設定の既定は null のまま (初期値を使う)、 設定した既定・数の上限は戻る", async () => {
    const repo = new OrgBudgetConfigRepo(testDbPort(makeTestDb()));
    const plain = companyConfig("sub1");
    await repo.putCompany(plain, 1);
    expect(await repo.getCompany("sub1")).toEqual(plain);
    const full = companyConfig("sub1", {
      day: budgetLimit(5, null), session: NO_LIMIT,
      verifiedPerson: { day: NO_LIMIT, month: budgetLimit(20, 200) }, newcomerPerson: { day: budgetLimit(0.5, 5), month: budgetLimit(2, 20) },
      maxSessions: 3, maxSessionsPerPerson: 1, maxNewRequestersPerDay: 0,
    });
    await repo.putCompany(full, 2);
    expect(await repo.getCompany("sub1")).toEqual(full);
    await repo.putCompany(companyConfig("hq"), 3);
    expect((await repo.listCompanies()).map((company) => company.companyId)).toEqual(["hq", "sub1"]);
  });

  it("人の上書きは項目ごと。 null で消す。 確認済みの印", async () => {
    const db = makeTestDb();
    const repo = new OrgBudgetConfigRepo(testDbPort(db));
    expect(await repo.getPerson("p1")).toBeNull();
    db.prepare(`INSERT INTO org_budget_people (id, company_id, created_at, created_day, last_used_at) VALUES ('p1', 'sub1', 1, '2026-12-09', 1)`).run();
    expect(await repo.getPerson("p1")).toEqual({ personId: "p1", companyId: "sub1", verified: false, override: null });
    await repo.putPersonOverride("p1", { month: budgetLimit(50, null), session: NO_LIMIT }, 1);
    expect((await repo.getPerson("p1"))!.override).toEqual({ month: budgetLimit(50, null), session: NO_LIMIT });
    expect(await repo.setVerified("p1", true)).toBe(true);
    expect((await repo.getPerson("p1"))!.verified).toBe(true);
    await repo.putPersonOverride("p1", null, 2);
    expect((await repo.getPerson("p1"))!.override).toBeNull();
    expect(await repo.setVerified("nobody", true)).toBe(false);
  });

  it("Cc 自身の枠と停止スイッチ", async () => {
    const repo = new OrgBudgetConfigRepo(testDbPort(makeTestDb()));
    expect(await repo.getSelf()).toBeNull();
    await repo.putSelf({ day: budgetLimit(1, null), month: NO_LIMIT }, 1);
    expect(await repo.getSelf()).toEqual({ day: budgetLimit(1, null), month: NO_LIMIT });
    expect(await repo.isStopped()).toBe(false);
    await repo.setStopped(true, "incident", 1);
    expect(await repo.isStopped()).toBe(true);
    await repo.setStopped(false, "resolved", 2);
    expect(await repo.isStopped()).toBe(false);
  });
});
