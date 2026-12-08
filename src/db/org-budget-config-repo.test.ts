import { describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { budgetLimit, NO_LIMIT } from "../org-budget/budget-amount.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { OrgBudgetConfigRepo } from "./org-budget-config-repo.js";

describe("OrgBudgetConfigRepo", () => {
  it("組織の段を書いて読む (ベンダーごと)", () => {
    const repo = new OrgBudgetConfigRepo(makeTestDb());
    expect(repo.getOrg("anthropic")).toBeNull();
    const org = orgConfig({ day: budgetLimit(10, 100), month: budgetLimit(100, null), reserveMicroUsd: 20_000_000 });
    repo.putOrg(org, 1);
    expect(repo.getOrg("anthropic")).toEqual(org);
    expect(repo.getOrg("openai")).toBeNull();
  });

  it("会社の段: 未設定の既定は null のまま (初期値を使う)、 設定した既定・数の上限は戻る", () => {
    const repo = new OrgBudgetConfigRepo(makeTestDb());
    const plain = companyConfig("sub1");
    repo.putCompany(plain, 1);
    expect(repo.getCompany("sub1")).toEqual(plain);
    const full = companyConfig("sub1", {
      day: budgetLimit(5, null), session: NO_LIMIT,
      verifiedPerson: { day: NO_LIMIT, month: budgetLimit(20, 200) }, newcomerPerson: { day: budgetLimit(0.5, 5), month: budgetLimit(2, 20) },
      maxSessions: 3, maxSessionsPerPerson: 1, maxNewRequestersPerDay: 0,
    });
    repo.putCompany(full, 2);
    expect(repo.getCompany("sub1")).toEqual(full);
    repo.putCompany(companyConfig("hq"), 3);
    expect(repo.listCompanies().map((company) => company.companyId)).toEqual(["hq", "sub1"]);
  });

  it("人の上書きは項目ごと。 null で消す。 確認済みの印", () => {
    const db = makeTestDb();
    const repo = new OrgBudgetConfigRepo(db);
    expect(repo.getPerson("p1")).toBeNull();
    db.prepare(`INSERT INTO org_budget_people (id, company_id, created_at, created_day, last_used_at) VALUES ('p1', 'sub1', 1, '2026-12-09', 1)`).run();
    expect(repo.getPerson("p1")).toEqual({ personId: "p1", companyId: "sub1", verified: false, override: null });
    repo.putPersonOverride("p1", { month: budgetLimit(50, null), session: NO_LIMIT }, 1);
    expect(repo.getPerson("p1")!.override).toEqual({ month: budgetLimit(50, null), session: NO_LIMIT });
    expect(repo.setVerified("p1", true)).toBe(true);
    expect(repo.getPerson("p1")!.verified).toBe(true);
    repo.putPersonOverride("p1", null, 2);
    expect(repo.getPerson("p1")!.override).toBeNull();
    expect(repo.setVerified("nobody", true)).toBe(false);
  });

  it("Cc 自身の枠と停止スイッチ", () => {
    const repo = new OrgBudgetConfigRepo(makeTestDb());
    expect(repo.getSelf()).toBeNull();
    repo.putSelf({ day: budgetLimit(1, null), month: NO_LIMIT }, 1);
    expect(repo.getSelf()).toEqual({ day: budgetLimit(1, null), month: NO_LIMIT });
    expect(repo.isStopped()).toBe(false);
    repo.setStopped(true, "incident", 1);
    expect(repo.isStopped()).toBe(true);
    repo.setStopped(false, "resolved", 2);
    expect(repo.isStopped()).toBe(false);
  });
});
