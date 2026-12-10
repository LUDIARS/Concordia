/**
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1 の 5・§12 (D8)
 * 会社ごとの同時セッション上限は、 組織キーのセッションだけを数え、 会社の段の設定から上限を取る。
 * 数え方は実の DB (一時の SQLite) で確かめる。
 */
import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { companyConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { OrgBudgetSessionsRepo } from "../db/org-budget-sessions-repo.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { ORG_BUDGET_DEFAULTS } from "./budget-defaults.js";
import { buildOrgKeySessionCapRows } from "./org-key-session-caps.js";

const NOW = 1_765_000_000;

async function addSession(repo: SessionsRepo, id: string, provider: string, metadata: Record<string, unknown> | null): Promise<void> {
  await repo.insertSession({
    id, provider: provider as never, repo_path: "/w", repo_origin: null, branch: null, host: "h",
    started_at: NOW, last_seen_at: NOW, transcript_path: null, metadata: metadata ? JSON.stringify(metadata) : null,
  });
}

describe("OrgBudgetSessionsRepo.activeByCompany", () => {
  it("counts only active org-key sessions by the budget mark, the same mark the launch check counts", async () => {
    const db = makeTestDb();
    const repo = new SessionsRepo(testDbPort(db));
    await addSession(repo, "c1", "consult-api", { consult_api: { org_budget: { company_id: "sub1", person_id: "p1" } }, subsidiary_id: "sub1" });
    await addSession(repo, "c2", "consult-api", { consult_api: { org_budget: { company_id: "sub1", person_id: "p2" } } });
    // 印の無いセッションは起動前の判定でも数えないので、 画面でも数えない。
    await addSession(repo, "c3", "consult-api", null);
    await addSession(repo, "c5", "consult-api", { subsidiary_id: "sub1" });
    await addSession(repo, "c4", "consult-api", { consult_api: { org_budget: { company_id: "hq" } } });
    await addSession(repo, "ended", "consult-api", { consult_api: { org_budget: { company_id: "sub1" } } });
    await repo.setStatus("ended", "ended", NOW, NOW);
    // 個人契約のセッション (CLI) は、 同じ会社でも数えない。
    await addSession(repo, "cli-hq", "claude", null);
    await addSession(repo, "cli-sub", "claude", { subsidiary_id: "sub1" });
    await addSession(repo, "broken", "consult-api", "{" as never);
    const counts = await new OrgBudgetSessionsRepo(testDbPort(db)).activeByCompany();
    expect(Object.fromEntries(counts)).toEqual({ sub1: 2, hq: 1 });
    const repoCounts = new OrgBudgetSessionsRepo(testDbPort(db));
    expect(await repoCounts.activeForCompany("sub1")).toBe(counts.get("sub1"));
    expect(await repoCounts.activeForCompany("hq")).toBe(counts.get("hq"));
  });
});

describe("buildOrgKeySessionCapRows", () => {
  it("takes the caps from the company tier, puts the head office first and marks reached companies", () => {
    const rows = buildOrgKeySessionCapRows({
      companies: [
        { companyId: "sub1", name: "alpha", config: companyConfig("sub1", { maxSessions: 2, maxSessionsPerPerson: 1 }) },
        { companyId: "hq", name: "本社", config: null },
        { companyId: "sub2", name: "beta", config: companyConfig("sub2", { maxSessions: 0 }) },
      ],
      active: new Map([["sub1", 2], ["hq", 7]]),
    });
    expect(rows).toEqual([
      { company_id: "hq", name: "本社", head_office: true, active: 7, max: null, max_per_person: ORG_BUDGET_DEFAULTS.maxSessionsPerPerson, reached: false },
      { company_id: "sub1", name: "alpha", head_office: false, active: 2, max: 2, max_per_person: 1, reached: true },
      // 上限 0 は「受けない」(起動前の判定と同じ)。
      { company_id: "sub2", name: "beta", head_office: false, active: 0, max: 0, max_per_person: ORG_BUDGET_DEFAULTS.maxSessionsPerPerson, reached: true },
    ]);
  });
});
