import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { makeTestDb, makeTestDir, testDbPort } from "../../tests/helpers/db.js";
import { FakeKvs, fakeConcordiaKvs } from "../../tests/helpers/fake-kvs.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { adminResettingLimitMarks, createOrgBudgetRuntime } from "../bootstrap/org-budget-runtime.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { budgetLimit } from "../org-budget/budget-amount.js";
import { PLAIN_PROTECTOR } from "../org-budget/budget-key-file.js";
import type { OrgBudgetAdmin } from "../org-budget/org-budget-admin.js";
import type { PortOrgBudgetStore } from "../org-budget/port-org-budget-store.js";
import { NO_KVS } from "./concordia-kvs.js";
import { consultLimitMarkTtlMs, KvsConsultLimitMarks, type ConsultLimitMarkStore } from "./consult-limit-marks.js";
import { KvsRequesterKey, parseKvsRequesterKey, resolveKvsRequesterKey } from "./kvs-requester-key.js";

// 日本時間 2026-12-09 12:00。
const NOW = Date.parse("2026-12-09T03:00:00Z");
const RAW_ID = "123456789012345678";
const HOUR = 3_600_000;
const launch = { platform: "discord" as const, requesterId: RAW_ID, subsidiaryId: "sub1", vendor: "anthropic" as const, model: "claude-opus-5-5", blocked: false };
const KEY = new KvsRequesterKey(Buffer.alloc(32, 9));

function marks(fake = new FakeKvs()) {
  return { fake, store: new KvsConsultLimitMarks(fakeConcordiaKvs(fake), KEY, () => NOW) };
}

describe("KVS の人ごとのキーの HMAC (SPEC-CC-KVS-RATE-LIMIT)", () => {
  it("生の ID ではなく鍵ごとに違う 16 進 64 文字を返す。 受付の形でない ID は null", () => {
    const hash = KEY.forRequester("discord", RAW_ID);
    expect(hash).toMatch(/^[0-9a-f]{64}$/);
    expect(hash).not.toContain(RAW_ID);
    expect(new KvsRequesterKey(Buffer.alloc(32, 8)).forRequester("discord", RAW_ID)).not.toBe(hash);
    expect(KEY.forRequester("discord", "not an id")).toBeNull();
  });

  it("鍵の値は文字列・JSON に出さない。 短い鍵・壊れた値は断る", () => {
    expect(String(KEY)).toBe("KvsRequesterKey");
    expect(JSON.stringify({ key: KEY })).toBe('{"key":"KvsRequesterKey"}');
    expect(() => new KvsRequesterKey(Buffer.alloc(16, 1))).toThrow();
    expect(() => parseKvsRequesterKey("not base64 !")).toThrow(/malformed/);
    expect(parseKvsRequesterKey(Buffer.alloc(32, 9).toString("base64")).forRequester("discord", RAW_ID)).toBe(KEY.forRequester("discord", RAW_ID));
  });

  it("env の鍵を先に使い、 無ければ鍵ファイルを作って次からはそれを読む", () => {
    const dir = makeTestDir("concordia-kvs-key-");
    const dbPath = join(dir, "concordia.db");
    const fromEnv = resolveKvsRequesterKey({ dbPath, env: { CONCORDIA_KVS_HMAC_KEY: Buffer.alloc(32, 9).toString("base64") }, protector: PLAIN_PROTECTOR });
    expect(fromEnv.source).toBe("env");
    expect(resolveKvsRequesterKey({ dbPath, env: { CONCORDIA_KVS_HMAC_KEY: "!!" }, protector: PLAIN_PROTECTOR })).toEqual({ key: null, source: "invalid" });
    const created = resolveKvsRequesterKey({ dbPath, env: {}, protector: PLAIN_PROTECTOR });
    expect(created.source).toBe("created");
    const loaded = resolveKvsRequesterKey({ dbPath, env: {}, protector: PLAIN_PROTECTOR });
    expect(loaded.source).toBe("file");
    expect(loaded.key!.forRequester("discord", RAW_ID)).toBe(created.key!.forRequester("discord", RAW_ID));
  });
});

describe("相談の上限に達した印 (SPEC-CC-KVS-RATE-LIMIT)", () => {
  it("印の TTL は日本時間の次の 0 時から 1 時間後まで (最長 25 時間)", () => {
    expect(consultLimitMarkTtlMs(NOW)).toBe(13 * HOUR);
    // 日本時間 0 時ちょうどなら 25 時間。
    expect(consultLimitMarkTtlMs(Date.parse("2026-12-08T15:00:00Z"))).toBe(25 * HOUR);
    expect(consultLimitMarkTtlMs(Date.parse("2026-12-09T14:59:59Z"))).toBe(HOUR + 1_000);
  });

  it("印を置くと理由が読め、 キーには生の ID が無く TTL が付く", async () => {
    const { fake, store } = marks();
    expect(await store.markedReason("discord", RAW_ID)).toBeNull();
    await store.mark("person_month", "discord", RAW_ID);
    expect(await store.markedReason("discord", RAW_ID)).toBe("person_month");
    expect(await store.markedReason("discord", "223456789012345678")).toBeNull();
    const keys = [...fake.entries.keys()];
    expect(keys).toHaveLength(1);
    expect(keys[0]).toMatch(/^concordia:consult:limit:0:person_month:[0-9a-f]{64}$/);
    expect(keys.join()).not.toContain(RAW_ID);
    expect(fake.pttl(keys[0]!)).toBe(13 * HOUR);
  });

  it("世代を上げると前の印は読まれない", async () => {
    const { fake, store } = marks();
    await store.mark("person_day", "discord", RAW_ID);
    await store.reset();
    expect(await store.markedReason("discord", RAW_ID)).toBeNull();
    expect(fake.keysWithoutTtl()).toEqual([]);
  });

  it("KVS が無い・落ちている・鍵が無いときは印を使わない", async () => {
    expect(await new KvsConsultLimitMarks(NO_KVS, KEY).markedReason("discord", RAW_ID)).toBeNull();
    const fake = new FakeKvs();
    expect(await new KvsConsultLimitMarks(fakeConcordiaKvs(fake), null).markedReason("discord", RAW_ID)).toBeNull();
    await new KvsConsultLimitMarks(fakeConcordiaKvs(fake), null).mark("person_day", "discord", RAW_ID);
    expect(fake.entries.size).toBe(0);
    const { fake: downFake, store } = marks();
    await store.mark("person_day", "discord", RAW_ID);
    downFake.down = true;
    expect(await store.markedReason("discord", RAW_ID)).toBeNull();
    await expect(store.mark("person_day", "discord", RAW_ID)).resolves.toBeUndefined();
    await expect(store.reset()).resolves.toBeUndefined();
  });
});

async function boot(limitMarks: ConsultLimitMarkStore) {
  const db = makeTestDb();
  const config = new OrgBudgetConfigRepo(testDbPort(db));
  await config.putOrg(orgConfig({ month: budgetLimit(100, null) }), NOW);
  await config.putCompany(companyConfig("sub1", { month: budgetLimit(50, null) }), NOW);
  const runtime = await createOrgBudgetRuntime({
    db: testDbPort(db), dbPath: join(makeTestDir("concordia-kvs-okb-"), "concordia.db"),
    keyEnv: { requesterKeys: null, vendorUserIdKey: null },
    log: { info: () => {}, warn: () => {}, error: () => {} },
    subsidiaries: async () => [], notifyOwner: () => {}, report: () => {},
    nowMs: () => NOW, protector: PLAIN_PROTECTOR, startJobs: false, limitMarks,
  });
  return { db, runtime };
}

/** 人の日の使用量を上限まで使った形にする (起動前の判定が person_day で断るように)。 */
function exhaustPersonDay(store: PortOrgBudgetStore): void {
  const original = store.usageSnapshot.bind(store);
  store.usageSnapshot = (async (input: Parameters<PortOrgBudgetStore["usageSnapshot"]>[0]) => {
    const snapshot = await original(input);
    return {
      ...snapshot,
      tiers: snapshot.tiers.map((usage) => (usage.limits.tier.kind === "person" ? { ...usage, day: { microUsd: Number.MAX_SAFE_INTEGER / 4, turns: 1_000_000 } } : usage)),
    };
  }) as PortOrgBudgetStore["usageSnapshot"];
}

describe("起動前の判定と印 (F5a、 org-key-budget §6.3)", () => {
  it("人の日の上限で断ったら印を置き、 次は DB を読む前に同じ理由で断る", async () => {
    const { store: limitMarks } = marks();
    const { db, runtime } = await boot(limitMarks);
    expect((await runtime.budget.admitLaunch(launch)).ok).toBe(true);
    exhaustPersonDay(runtime.store);
    expect(await runtime.budget.admitLaunch(launch)).toEqual({ ok: false, reason: "person_day" });
    expect(await limitMarks.markedReason("discord", RAW_ID)).toBe("person_day");

    let resolves = 0;
    const resolveRequester = runtime.store.resolveRequester.bind(runtime.store);
    runtime.store.resolveRequester = (async (input: Parameters<PortOrgBudgetStore["resolveRequester"]>[0]) => {
      resolves += 1;
      return resolveRequester(input);
    }) as PortOrgBudgetStore["resolveRequester"];
    expect(await runtime.budget.admitLaunch(launch)).toEqual({ ok: false, reason: "person_day" });
    expect(resolves).toBe(0);
    const reasons = (db.prepare("SELECT reason, requester_hmac FROM org_budget_refusals ORDER BY id").all() as Array<{ reason: string; requester_hmac: string }>);
    expect(reasons.map((r) => r.reason)).toEqual(["person_day", "person_day"]);
    expect(JSON.stringify(reasons)).not.toContain(RAW_ID);
  });

  it("印で通す判断はしない (印が無ければ DB で判定する)。 止めた依頼者には印を付けない", async () => {
    const { fake, store: limitMarks } = marks();
    const { runtime } = await boot(limitMarks);
    expect(await runtime.budget.admitLaunch({ ...launch, blocked: true })).toEqual({ ok: false, reason: "blocked_requester" });
    expect(fake.entries.size).toBe(0);
    expect((await runtime.budget.admitLaunch(launch)).ok).toBe(true);
  });

  it("管理の画面で上限を変えたら印の世代を上げ、 前の印では断らない", async () => {
    const { store: limitMarks } = marks();
    const { runtime } = await boot(limitMarks);
    await limitMarks.mark("person_day", "discord", RAW_ID);
    expect(await runtime.budget.admitLaunch(launch)).toEqual({ ok: false, reason: "person_day" });
    expect((await runtime.admin.putStop({ nowMs: NOW, stopped: false, reason: "test" })).ok).toBe(true);
    expect(await limitMarks.markedReason("discord", RAW_ID)).toBeNull();
    expect((await runtime.budget.admitLaunch(launch)).ok).toBe(true);
  });

  it("包みは上限に関わる書き込みのときだけ世代を上げ、 失敗しても上げる。 ほかの口はそのまま", async () => {
    let resets = 0;
    const store: ConsultLimitMarkStore = { markedReason: async () => null, mark: async () => undefined, reset: async () => { resets += 1; } };
    const admin = {
      putOrg: async () => "ok",
      putCompany: async () => { throw new Error("rejected"); },
      overview: async () => "view",
    } as unknown as OrgBudgetAdmin;
    const wrapped = adminResettingLimitMarks(admin, store);
    expect(await wrapped.putOrg(undefined as never)).toBe("ok");
    await expect(wrapped.putCompany(undefined as never)).rejects.toThrow("rejected");
    expect(await (wrapped as unknown as { overview(): Promise<string> }).overview()).toBe("view");
    expect(resets).toBe(2);
    expect(adminResettingLimitMarks(admin, null)).toBe(admin);
  });
});
