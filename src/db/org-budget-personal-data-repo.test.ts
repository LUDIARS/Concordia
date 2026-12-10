import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { usageCells } from "../org-budget/budget-usage-cells.js";
import { OrgBudgetPersonalDataRepo } from "./org-budget-personal-data-repo.js";

// HMAC と行 ID はすべて架空の値。
const A1 = "a".repeat(64);
const A2 = "b".repeat(64);
const OTHER = "c".repeat(64);

let db: ReturnType<typeof makeTestDb>;
let repo: OrgBudgetPersonalDataRepo;

function person(id: string, links: Array<{ id: string; platform: string; hmac: string }>, displayName = "表示名"): void {
  db.prepare(`INSERT INTO org_budget_people (id, company_id, display_name, verified, created_at, created_day, last_used_at) VALUES (?, 'hq', ?, 1, 1, '2026-12-01', 5)`)
    .run(id, displayName);
  for (const link of links) {
    db.prepare(`INSERT INTO org_budget_person_links (id, person_id, platform, hmac, key_version, created_at, updated_at) VALUES (?, ?, ?, ?, 1, 1, 1)`)
      .run(link.id, id, link.platform, link.hmac);
  }
}

function usage(tier: string, kind: string, key: string): void {
  db.prepare(`INSERT INTO org_budget_usage (tier_key, period_kind, period_key, settled_micro_usd, settled_turns, updated_at) VALUES (?, ?, ?, 10, 1, 1)`)
    .run(tier, kind, key);
}

function ledger(id: string, subject: string, hmac: string | null): void {
  db.prepare(`INSERT INTO org_budget_ledger (id, at, reserved_at, session_id, launch_kind, vendor, model, org_tier, company_tier, subject_tier,
      day_key, month_key, micro_usd, turns, reserved_micro_usd, price_version, requester_hmac, requester_key_version)
    VALUES (?, 1, 1, 's1', 'consult', 'anthropic', 'm', 'org:anthropic', 'company:hq', ?, '2026-12-01', '2026-12', 10, 1, 10, 'v1', ?, 1)`)
    .run(id, subject, hmac);
}

function reservation(id: string, subject: string, hmac: string | null): void {
  db.prepare(`INSERT INTO org_budget_reservations (id, created_at, expires_at, session_id, launch_kind, vendor, model, org_tier, company_tier, subject_tier,
      day_key, month_key, micro_usd, turns, price_version, requester_hmac, requester_key_version)
    VALUES (?, 1, 2, 's1', 'consult', 'anthropic', 'm', 'org:anthropic', 'company:hq', ?, '2026-12-01', '2026-12', 10, 1, 'v1', ?, 1)`)
    .run(id, subject, hmac);
}

beforeEach(() => {
  db = makeTestDb();
  repo = new OrgBudgetPersonalDataRepo(testDbPort(db));
  person("p-alice", [{ id: "l1", platform: "discord", hmac: A1 }]);
  person("p-bob", [{ id: "l3", platform: "discord", hmac: OTHER }], "Bob");
  usage("person:p-alice", "month", "2026-12");
  usage("person:p-alice", "session", "s1");
  usage("person:p-bob", "month", "2026-12");
  usage("company:hq", "month", "2026-12");
  db.prepare(`INSERT INTO org_budget_limits (tier_key, updated_at) VALUES ('person:p-alice', 1)`).run();
  ledger("g1", "person:p-alice", A1);
  ledger("g2", "person:p-bob", OTHER);
  reservation("r1", "person:p-alice", A1);
  db.prepare(`INSERT INTO org_budget_refusals (bucket_start, reason, stage, requester_hmac, first_at, last_at) VALUES (0, 'person_day', 'launch', ?, 1, 1)`).run(A1);
  db.prepare(`INSERT INTO org_budget_admin_log (at, action, target) VALUES (1, 'person.limits', 'person:p-alice'), (2, 'person.merge', 'person:p-bob,person:p-alice'), (3, 'org.put', 'org:anthropic')`).run();
});

describe("OrgBudgetPersonalDataRepo", () => {
  it("本人の HMAC から、 その人の行だけを書き出す (HMAC の値は出さない)", async () => {
    const out = await repo.exportByHmacs([A1, A2]);
    expect(out.org_budget_person_links).toEqual([{ platform: "discord", key_version: 1, created_at: 1, updated_at: 1 }]);
    expect(out.org_budget_people).toEqual([expect.objectContaining({ company_id: "hq", display_name: "表示名" })]);
    expect(out.org_budget_limits).toHaveLength(1);
    expect(out.org_budget_usage).toHaveLength(2);
    expect(out.org_budget_ledger).toEqual([expect.objectContaining({ micro_usd: 10, model: "m" })]);
    expect(out.org_budget_reservations).toHaveLength(1);
    expect(out.org_budget_refusals).toHaveLength(1);
    expect(out.org_budget_admin_log.map((row) => row.action)).toEqual(["person.limits", "person.merge"]);
    expect(JSON.stringify(out)).not.toContain(A1);
    expect(Object.values(await repo.exportByHmacs([])).every((rows) => rows.length === 0)).toBe(true);
  });

  it("ひも付けが無くなった依頼者の行と、 その人の上書き・集計を消し、 台帳と予約の人の段を外す (会社の額は残す)", async () => {
    const counts = await repo.eraseByHmacs([A1]);
    expect(counts).toEqual({
      org_budget_person_links: 1, org_budget_people: 1, org_budget_limits: 1, org_budget_usage: 2,
      org_budget_reservations: 1, org_budget_ledger: 1, org_budget_refusals: 1, org_budget_admin_log: 2,
    });
    expect(db.prepare(`SELECT id FROM org_budget_people`).all()).toEqual([{ id: "p-bob" }]);
    expect(db.prepare(`SELECT tier_key FROM org_budget_usage ORDER BY tier_key`).all()).toEqual([{ tier_key: "company:hq" }, { tier_key: "person:p-bob" }]);
    expect(db.prepare(`SELECT subject_tier, requester_hmac, requester_key_version, micro_usd FROM org_budget_ledger WHERE id = 'g1'`).get())
      .toEqual({ subject_tier: "redacted", requester_hmac: "redacted", requester_key_version: null, micro_usd: 10 });
    expect(db.prepare(`SELECT subject_tier, requester_hmac FROM org_budget_ledger WHERE id = 'g2'`).get()).toEqual({ subject_tier: "person:p-bob", requester_hmac: OTHER });
    expect(db.prepare(`SELECT subject_tier, requester_hmac FROM org_budget_reservations`).get()).toEqual({ subject_tier: "redacted", requester_hmac: "redacted" });
    expect((db.prepare(`SELECT requester_hmac FROM org_budget_refusals`).get() as { requester_hmac: string }).requester_hmac).toMatch(/^redacted:\d+$/);
    expect(db.prepare(`SELECT target FROM org_budget_admin_log ORDER BY id`).all())
      .toEqual([{ target: "redacted" }, { target: "person:p-bob,redacted" }, { target: "org:anthropic" }]);
    // 2 回目は対象が見つからず 0 件。
    expect(Object.values(await repo.eraseByHmacs([A1])).every((n) => n === 0)).toBe(true);
  });

  it("人の段を外した行は、 会社・組織の升目だけを数える", async () => {
    const cells = usageCells({ orgTier: "org:anthropic", companyTier: "company:hq", subjectTier: "redacted", dayKey: "2026-12-01", monthKey: "2026-12", sessionId: "s1" });
    expect(cells.map((cell) => cell.tierKey)).toEqual(["org:anthropic", "org:anthropic", "company:hq", "company:hq"]);
  });

  it("ほかの platform のひも付けが残る依頼者は、 行を残して表示名だけを消す (予算の判定を保つ)", async () => {
    db.prepare(`INSERT INTO org_budget_person_links (id, person_id, platform, hmac, key_version, created_at, updated_at) VALUES ('l2', 'p-alice', 'slack', ?, 1, 1, 1)`).run(A2);
    const counts = await repo.eraseByHmacs([A1]);
    expect(counts).toMatchObject({ org_budget_person_links: 1, org_budget_people: 1, org_budget_limits: 0, org_budget_usage: 0, org_budget_ledger: 1 });
    expect(db.prepare(`SELECT display_name FROM org_budget_people WHERE id = 'p-alice'`).get()).toEqual({ display_name: "" });
    expect(db.prepare(`SELECT subject_tier, requester_hmac FROM org_budget_ledger WHERE id = 'g1'`).get()).toEqual({ subject_tier: "person:p-alice", requester_hmac: "redacted" });
    expect(db.prepare(`SELECT target FROM org_budget_admin_log WHERE id = 1`).get()).toEqual({ target: "person:p-alice" });
  });
});
