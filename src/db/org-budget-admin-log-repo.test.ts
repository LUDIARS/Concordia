import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { OrgBudgetAdminLogRepo, REDACTED_TARGET } from "./org-budget-admin-log-repo.js";
import { OrgBudgetNoticesRepo } from "./org-budget-notices-repo.js";

const DAY = 86_400_000;

describe("OrgBudgetAdminLogRepo の保存期間 (spec §10.3)", () => {
  it("1 年より前の行を消し、 180 日より前の人の印を redacted にする", async () => {
    const repo = new OrgBudgetAdminLogRepo(testDbPort(makeTestDb()));
    const now = 400 * DAY;
    await repo.append({ at: now - 370 * DAY, action: "org.put", target: "org:anthropic", before: null, after: { a: 1 }, reason: "" });
    await repo.append({ at: now - 200 * DAY, action: "person.limits", target: "person:p1", before: null, after: null, reason: "" });
    await repo.append({ at: now - 10 * DAY, action: "person.limits", target: "person:p2", before: null, after: null, reason: "" });
    expect(await repo.purgeOlderThan(now - 365 * DAY, 100)).toBe(1);
    expect(await repo.redactPersonTargetsOlderThan(now - 180 * DAY, 100)).toBe(1);
    const { rows, total } = await repo.list({ limit: 10, offset: 0 });
    expect(total).toBe(2);
    expect(rows.map((row) => row.target)).toEqual(["person:p2", REDACTED_TARGET]);
  });
});

describe("OrgBudgetNoticesRepo", () => {
  it("同じ段・期間・しきい値の印は 1 回だけ付き、 期限で消える", async () => {
    const repo = new OrgBudgetNoticesRepo(testDbPort(makeTestDb()));
    const key = { tierKey: "company:sub1", periodKind: "month" as const, periodKey: "2026-12" };
    expect(await repo.mark(key, 0.8, 1_000)).toBe(true);
    expect(await repo.mark(key, 0.8, 2_000)).toBe(false);
    expect(await repo.notified(key)).toEqual([0.8]);
    expect(await repo.purgeOlderThan(1_500, 10)).toBe(1);
    expect(await repo.notified(key)).toEqual([]);
  });
});
