import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { OrgBudgetUsageRepo } from "../db/org-budget-usage-repo.js";
import { budgetLimit } from "./budget-amount.js";
import { PortOrgBudgetThresholdNotifier, type OrgBudgetOwnerNotice } from "./port-org-budget-threshold-notifier.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");

async function setup() {
  const db = makeTestDb();
  const port = testDbPort(db);
  const config = new OrgBudgetConfigRepo(port);
  await config.putOrg(orgConfig({ month: budgetLimit(100, null) }), NOW);
  await config.putCompany(companyConfig("sub1", { day: budgetLimit(10, null), month: budgetLimit(50, null) }), NOW);
  const usage = new OrgBudgetUsageRepo(port);
  const sent: OrgBudgetOwnerNotice[] = [];
  const notifier = new PortOrgBudgetThresholdNotifier({ db: port, companyName: async (id) => (id === "sub1" ? "子会社A" : id), send: (notice) => { sent.push(notice); } });
  const spend = (tierKey: string, microUsd: number, reservedMicroUsd = 0) => usage.apply(
    [{ tierKey, periodKind: "day", periodKey: "2026-12-09" }, { tierKey, periodKind: "month", periodKey: "2026-12" }],
    { settled: { microUsd, turns: 0 }, reserved: { microUsd: reservedMicroUsd, turns: 0 } }, NOW,
  );
  return { db, notifier, sent, spend };
}

describe("PortOrgBudgetThresholdNotifier (spec §6.4)", () => {
  it("80% と 100% に達したら段・期間ごとに 1 回だけ知らせる", async () => {
    const { notifier, sent, spend } = await setup();
    await spend("company:sub1", 7_000_000);
    expect(await notifier.check(NOW)).toBe(0);
    await spend("company:sub1", 1_000_000); // 日 8 USD / 10 USD = 80%
    expect(await notifier.check(NOW)).toBe(1);
    expect(sent[0]).toMatchObject({ tierKey: "company:sub1", periodKind: "day", threshold: 0.8 });
    expect(await notifier.check(NOW)).toBe(0);
    await spend("company:sub1", 2_000_000); // 日 100%
    expect(await notifier.check(NOW)).toBe(1);
    expect(sent[1]).toMatchObject({ periodKind: "day", threshold: 1 });
    expect(sent[1]?.text).toBe("子会社A (今日)の相談の予算が上限に達しました。WebUI で確かめてください。");
  });

  it("一度に 2 つのしきい値を越えたら大きい方だけを知らせ、 両方に印を付ける", async () => {
    const { notifier, sent, spend, db } = await setup();
    await spend("org:anthropic", 100_000_000);
    expect(await notifier.check(NOW)).toBe(1);
    expect(sent[0]).toMatchObject({ tierKey: "org:anthropic", periodKind: "month", threshold: 1 });
    expect(sent[0]?.text).toContain("組織 (Anthropic) (今月)");
    expect(db.prepare(`SELECT COUNT(*) AS n FROM org_budget_notices WHERE tier_key = 'org:anthropic'`).get()).toEqual({ n: 2 });
  });

  it("予約中は数えない。 文に金額・割合を出さない (CC-OKB-INV-08)", async () => {
    const { notifier, sent, spend } = await setup();
    await spend("company:sub1", 0, 50_000_000);
    expect(await notifier.check(NOW)).toBe(0);
    await spend("company:sub1", 50_000_000);
    await notifier.check(NOW);
    expect(sent.length).toBeGreaterThan(0);
    for (const notice of sent) expect(notice.text).not.toMatch(/[0-9０-９%$]/);
  });
});
