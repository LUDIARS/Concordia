import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { RetentionPolicyError } from "../retention/policy.js";
import { createRetentionRuntime } from "../retention/retention-runtime.js";
import { OrgBudgetRetentionRepo } from "./org-budget-retention-repo.js";

const DAY = 24 * 60 * 60 * 1000;
// 2026-12-09 00:00 JST。
const NOW = Date.UTC(2026, 11, 8, 15, 0, 0);

let db: ReturnType<typeof makeTestDb>;
let repo: OrgBudgetRetentionRepo;

beforeEach(() => {
  db = makeTestDb();
  repo = new OrgBudgetRetentionRepo(testDbPort(db));
});

function usage(tier: string, kind: string, key: string, updatedAt = NOW): void {
  db.prepare(`INSERT INTO org_budget_usage (tier_key, period_kind, period_key, updated_at) VALUES (?, ?, ?, ?)`).run(tier, kind, key, updatedAt);
}
const usageKeys = () => (db.prepare(`SELECT tier_key || ' ' || period_kind || ' ' || period_key AS k FROM org_budget_usage ORDER BY k`).all() as Array<{ k: string }>).map((r) => r.k);

function ledger(id: string, at: number): void {
  db.prepare(`INSERT INTO org_budget_ledger (id, at, reserved_at, launch_kind, vendor, model, org_tier, company_tier, subject_tier,
      day_key, month_key, micro_usd, turns, reserved_micro_usd, price_version) VALUES (?, ?, ?, 'self', 'anthropic', 'm', 'org:anthropic', 'company:hq', 'self', 'd', 'm', 1, 1, 1, 'v1')`)
    .run(id, at, at);
}

describe("OrgBudgetRetentionRepo", () => {
  it("日の集計は 35 日、 人の段の月は 180 日、 会社・組織の段の月は 13 か月で消す (期限を含む日・月は残す)", async () => {
    usage("company:hq", "day", "2026-11-03");
    usage("company:hq", "day", "2026-11-04");
    usage("person:p1", "month", "2026-05");
    usage("person:p1", "month", "2026-06");
    usage("company:hq", "month", "2025-10");
    usage("company:hq", "month", "2025-11");
    usage("org:anthropic", "month", "2025-11");
    expect(await repo.purgeDayUsageBefore(NOW - 35 * DAY, 100)).toBe(1);
    expect(await repo.purgePersonMonthUsageBefore(NOW - 180 * DAY, 100)).toBe(1);
    expect(await repo.purgeTierMonthUsageBefore(NOW - 396 * DAY, 100)).toBe(1);
    expect(usageKeys()).toEqual([
      "company:hq day 2026-11-04", "company:hq month 2025-11", "org:anthropic month 2025-11", "person:p1 month 2026-06",
    ]);
  });

  it("台帳・止めた記録・人のセッションの集計を期限で消す", async () => {
    ledger("old", NOW - 181 * DAY);
    ledger("new", NOW - 179 * DAY);
    db.prepare(`INSERT INTO org_budget_refusals (bucket_start, reason, stage, first_at, last_at) VALUES (0, 'x', 'launch', 1, ?), (1, 'x', 'launch', 1, ?)`)
      .run(NOW - 181 * DAY, NOW);
    usage("person:p1", "session", "s-old", NOW - 181 * DAY);
    usage("person:p1", "session", "s-new", NOW);
    const cutoff = NOW - 180 * DAY;
    expect(await repo.purgeLedgerOlderThan(cutoff, 100)).toBe(1);
    expect(await repo.purgeRefusalsOlderThan(cutoff, 100)).toBe(1);
    expect(await repo.purgeSessionUsageOlderThan(cutoff, 100)).toBe(1);
    expect(db.prepare(`SELECT id FROM org_budget_ledger`).all()).toEqual([{ id: "new" }]);
    expect(usageKeys()).toEqual(["person:p1 session s-new"]);
  });

  it("最後の使用から 180 日の依頼者を、 ひも付け・人の上書き・人の段の集計と一緒に消す", async () => {
    for (const [id, lastUsed] of [["p-old", NOW - 181 * DAY], ["p-new", NOW - DAY]] as const) {
      db.prepare(`INSERT INTO org_budget_people (id, company_id, created_at, created_day, last_used_at) VALUES (?, 'hq', 1, 'd', ?)`).run(id, lastUsed);
      db.prepare(`INSERT INTO org_budget_person_links (id, person_id, platform, hmac, key_version, created_at, updated_at) VALUES (?, ?, 'discord', ?, 1, 1, 1)`)
        .run(`l-${id}`, id, `h-${id}`);
      db.prepare(`INSERT INTO org_budget_limits (tier_key, updated_at) VALUES (?, 1)`).run(`person:${id}`);
      usage(`person:${id}`, "month", "2026-12");
    }
    expect(await repo.purgeInactivePeople(NOW - 180 * DAY, 100)).toBe(1);
    expect(db.prepare(`SELECT id FROM org_budget_people`).all()).toEqual([{ id: "p-new" }]);
    expect(db.prepare(`SELECT person_id FROM org_budget_person_links`).all()).toEqual([{ person_id: "p-new" }]);
    expect(db.prepare(`SELECT tier_key FROM org_budget_limits`).all()).toEqual([{ tier_key: "person:p-new" }]);
    expect(usageKeys()).toEqual(["person:p-new month 2026-12"]);
  });
});

describe("保存期間の掃除に載せた組織キー予算の手順", () => {
  it("掃除の 1 周期で予算の表と規約違反の印を期限で消す", async () => {
    ledger("old", NOW - 200 * DAY);
    db.prepare(`INSERT INTO consult_requester_block_marks (platform, hmac, key_version, reason_kind, created_at) VALUES ('discord', 'h1', 1, 'policy_violation', ?), ('discord', 'h2', 1, 'policy_violation', ?)`)
      .run(NOW - 400 * DAY, NOW - 10 * DAY);
    const runtime = createRetentionRuntime({
      db: testDbPort(db), env: {}, logArchiveDir: null, channelArchiveDir: null, delegationPromptsDir: null, logRowRetentionDays: 7,
      log: { info: () => {}, warn: () => {} }, nowMs: () => NOW,
    });
    const result = await runtime.run();
    expect(result.errors).toEqual([]);
    expect(result.rows["org-budget-ledger"]).toEqual({ changed: 1, truncated: false });
    expect(result.rows["consult-policy-violation-blocks"]).toEqual({ changed: 1, truncated: false });
    expect(db.prepare(`SELECT hmac FROM consult_requester_block_marks`).all()).toEqual([{ hmac: "h2" }]);
  });

  it("規約違反の印の期間は持ち主が env で変えられる (不正な値は起動で止める)", async () => {
    db.prepare(`INSERT INTO consult_requester_block_marks (platform, hmac, key_version, reason_kind, created_at) VALUES ('discord', 'h1', 1, 'policy_violation', ?)`)
      .run(NOW - 40 * DAY);
    const make = (value: string) => createRetentionRuntime({
      db: testDbPort(db), env: { CONCORDIA_POLICY_VIOLATION_BLOCK_RETENTION_DAYS: value }, logArchiveDir: null, channelArchiveDir: null,
      delegationPromptsDir: null, logRowRetentionDays: 7, log: { info: () => {}, warn: () => {} }, nowMs: () => NOW,
    });
    expect(() => make("0")).toThrow(RetentionPolicyError);
    await make("30").run();
    expect(db.prepare(`SELECT COUNT(*) AS n FROM consult_requester_block_marks`).get()).toEqual({ n: 0 });
  });
});
