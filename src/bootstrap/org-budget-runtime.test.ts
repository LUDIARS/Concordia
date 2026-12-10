import { existsSync, rmSync } from "node:fs";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { makeTestDb, makeTestDir, testDbPort } from "../../tests/helpers/db.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { budgetLimit } from "../org-budget/budget-amount.js";
import { PLAIN_PROTECTOR } from "../org-budget/budget-key-file.js";
import { REQUESTER_KEY_MISSING_NOTICE } from "../org-budget/org-budget-keys.js";
import {
  createOrgBudgetRuntime,
  nightlyReconcileDue,
  ORG_BUDGET_ERROR_SOURCE,
  reconcileSinceMs,
  REQUESTER_KEY_FILE_DELETED_NOTICE,
} from "./org-budget-runtime.js";

// 日本時間 2026-12-09 12:00。
const NOW = Date.parse("2026-12-09T03:00:00Z");
const RAW_ID = "123456789012345678";
const launch = { platform: "discord" as const, requesterId: RAW_ID, subsidiaryId: "sub1", vendor: "anthropic" as const, model: "claude-opus-5-5", blocked: false };

async function boot(db: ReturnType<typeof makeTestDb>, dataDir: string, keyEnv = { requesterKeys: null as string | null, vendorUserIdKey: null as string | null }) {
  const reports: Array<{ source: string; message: string }> = [];
  const errors: string[] = [];
  const runtime = await createOrgBudgetRuntime({
    db: testDbPort(db), dbPath: join(dataDir, "concordia.db"), keyEnv,
    log: { info: () => {}, warn: () => {}, error: (m) => { errors.push(m); } },
    subsidiaries: async () => [], notifyOwner: () => {},
    report: (source, message) => { reports.push({ source, message }); },
    nowMs: () => NOW, protector: PLAIN_PROTECTOR, startJobs: false,
  });
  return { runtime, reports, errors };
}

async function configure(db: ReturnType<typeof makeTestDb>) {
  const config = new OrgBudgetConfigRepo(testDbPort(db));
  await config.putOrg(orgConfig({ month: budgetLimit(100, null) }), NOW);
  await config.putCompany(companyConfig("sub1", { month: budgetLimit(50, null) }), NOW);
}

describe("createOrgBudgetRuntime (起動時の組織キー予算)", () => {
  it("初めての起動で鍵ファイルを DB と別のフォルダに作り、 次の起動では同じ鍵で同じ依頼者を引く", async () => {
    const db = makeTestDb();
    await configure(db);
    const dir = makeTestDir("concordia-okb-boot-");
    const first = await boot(db, dir);
    expect(first.runtime.requesterKeySource).toBe("created");
    expect(first.reports).toEqual([]);
    expect(existsSync(join(dir, "org-budget-keys", "requester-hmac.key"))).toBe(true);
    expect(existsSync(join(dir, "org-budget-keys", "vendor-user-id.key"))).toBe(true);
    expect(db.prepare("SELECT version, state FROM org_budget_hmac_keys").all()).toEqual([{ version: 1, state: "active" }]);
    const admitted = await first.runtime.budget.admitLaunch(launch);
    expect(admitted.ok).toBe(true);
    const second = await boot(db, dir);
    expect(second.runtime.requesterKeySource).toBe("file");
    expect(await second.runtime.budget.admitLaunch(launch)).toEqual(admitted);
  });

  it("鍵ファイルが消えたら、 夜の見回りで持ち主に知らせ、 次の起動からは依頼者を受けない (fail-closed)", async () => {
    const db = makeTestDb();
    await configure(db);
    const dir = makeTestDir("concordia-okb-boot-");
    const first = await boot(db, dir);
    expect((await first.runtime.budget.admitLaunch(launch)).ok).toBe(true);
    rmSync(join(dir, "org-budget-keys", "requester-hmac.key"));
    await first.runtime.nightly();
    expect(first.reports).toEqual([{ source: ORG_BUDGET_ERROR_SOURCE, message: REQUESTER_KEY_FILE_DELETED_NOTICE }]);
    // 同じ日にもう一度見回っても重ねて知らせない。
    await first.runtime.nightly();
    expect(first.reports).toHaveLength(1);

    const restarted = await boot(db, dir);
    expect(restarted.runtime.requesterKeySource).toBe("missing");
    expect(restarted.reports).toEqual([{ source: ORG_BUDGET_ERROR_SOURCE, message: REQUESTER_KEY_MISSING_NOTICE }]);
    expect(restarted.errors).toEqual([REQUESTER_KEY_MISSING_NOTICE]);
    // 作り直さない (前の HMAC と照合できない鍵で同じ人を新しい依頼者として数えない)。
    expect(existsSync(join(dir, "org-budget-keys", "requester-hmac.key"))).toBe(false);
    expect(await restarted.runtime.budget.admitLaunch(launch)).toEqual({ ok: false, reason: "requester_key_unavailable" });
  });

  it("env に鍵があれば env が優先し、 鍵ファイルを作らない", async () => {
    const db = makeTestDb();
    const dir = makeTestDir("concordia-okb-boot-");
    const { runtime } = await boot(db, dir, { requesterKeys: `3:${Buffer.alloc(32, 4).toString("base64")}`, vendorUserIdKey: Buffer.alloc(32, 6).toString("base64") });
    expect(runtime.requesterKeySource).toBe("env");
    expect(existsSync(join(dir, "org-budget-keys"))).toBe(false);
    expect(db.prepare("SELECT version FROM org_budget_hmac_keys").all()).toEqual([{ version: 3 }]);
  });

  it("夜の照合は日本時間 3 時以降に 1 日 1 回、 今月の頭 (の前日) から見る", () => {
    const jst = (iso: string) => Date.parse(`${iso}+09:00`);
    expect(nightlyReconcileDue(jst("2026-12-09T02:59:00"), null)).toBe(false);
    expect(nightlyReconcileDue(jst("2026-12-09T03:00:00"), null)).toBe(true);
    expect(nightlyReconcileDue(jst("2026-12-09T23:00:00"), "2026-12-09")).toBe(false);
    expect(nightlyReconcileDue(jst("2026-12-10T03:30:00"), "2026-12-09")).toBe(true);
    expect(reconcileSinceMs(jst("2026-12-09T03:00:00"))).toBe(jst("2026-11-30T00:00:00"));
  });
});
