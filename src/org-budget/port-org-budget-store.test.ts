import Database from "better-sqlite3";
import { spawn } from "node:child_process";
import { createRequire } from "node:module";
import { join, resolve } from "node:path";
import { pathToFileURL } from "node:url";
import { writeFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { registerCleanup } from "../../tests/helpers/cleanup.js";
import { makeTestDb, makeTestDir, testDbPort } from "../../tests/helpers/db.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { applyMigrations } from "../db/schema.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { OrgBudgetHmacKeysRepo } from "../db/org-budget-hmac-keys-repo.js";
import { priceTableVersion } from "../cost/price-table.js";
import { budgetLimit, NO_LIMIT } from "./budget-amount.js";
import { emptyOrgKeyCallUsage } from "./budget-settlement.js";
import type { ReserveInput } from "./org-budget-store.js";
import { RequesterHmacKeyring } from "./requester-hmac.js";
import { PortOrgBudgetStore } from "./port-org-budget-store.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");
const RAW_ID = "123456789012345678";
const KEY1 = { version: 1, key: Buffer.alloc(32, 7) };
const KEY2 = { version: 2, key: Buffer.alloc(32, 9) };

function sequentialIds(): () => string {
  let n = 0;
  return () => `id-${++n}`;
}

async function setup(options: { db?: Database.Database; keys?: Array<{ version: number; key: Buffer }> | null } = {}) {
  const db = options.db ?? makeTestDb();
  const port = testDbPort(db);
  const keyring = options.keys === null ? null : new RequesterHmacKeyring(options.keys ?? [KEY1]);
  const store = new PortOrgBudgetStore({ db: port, keyring, newId: sequentialIds() });
  await store.syncKeyVersions(NOW);
  const config = new OrgBudgetConfigRepo(port);
  await config.putOrg(orgConfig({ month: budgetLimit(100, null), reserveMicroUsd: 10_000_000 }), NOW);
  await config.putCompany(companyConfig("sub1", { month: budgetLimit(50, null) }), NOW);
  return { db, port, store, config };
}

async function person(store: PortOrgBudgetStore, companyId = "sub1", requesterId = RAW_ID) {
  const resolved = await store.resolveRequester({ nowMs: NOW, platform: "discord", requesterId, companyId });
  if (!resolved.ok) throw new Error(`requester not resolved: ${resolved.reason}`);
  return resolved;
}

function consult(personId: string, overrides: Partial<ReserveInput> = {}): ReserveInput {
  return {
    nowMs: NOW, launchKind: "consult", vendor: "anthropic", model: "claude-opus-5-5",
    subject: { kind: "person", personId, companyId: "sub1" }, sessionId: "s1",
    estimate: { microUsd: 100_000, turns: 1 }, requester: null, ...overrides,
  };
}

function usageRow(db: Database.Database, tierKey: string, kind: string, key: string) {
  return db.prepare(`SELECT settled_micro_usd AS sm, settled_turns AS st, reserved_micro_usd AS rm, reserved_turns AS rt
    FROM org_budget_usage WHERE tier_key = ? AND period_kind = ? AND period_key = ?`).get(tierKey, kind, key);
}

function allBudgetText(db: Database.Database): string {
  const tables = db.prepare(`SELECT name FROM sqlite_master WHERE type = 'table' AND name LIKE 'org_budget_%'`).all() as Array<{ name: string }>;
  return tables.map(({ name }) => JSON.stringify(db.prepare(`SELECT * FROM ${name}`).all())).join("\n");
}

describe("resolveRequester (依頼者の同定)", () => {
  it("初めての ID は会社に新しい行を作り、 2 回目は同じ行を返す。 生の ID はどの表にも残さない", async () => {
    const { db, store } = await setup();
    const first = await person(store);
    expect(first.created).toBe(true);
    expect(first.person).toEqual({ personId: "id-1", companyId: "sub1", verified: false, override: null });
    expect(first.requester).toEqual({ hmac: expect.stringMatching(/^[0-9a-f]{64}$/), keyVersion: 1 });
    const again = await person(store);
    expect(again).toMatchObject({ created: false, person: { personId: "id-1" }, requester: first.requester });
    expect(allBudgetText(db)).not.toContain(RAW_ID);
  });

  it("同じ ID でも別の会社の受付から来れば別の行", async () => {
    const { store } = await setup();
    const sub = await person(store, "sub1");
    const hq = await person(store, "hq");
    expect(hq.person.personId).not.toBe(sub.person.personId);
    expect(hq.requester.hmac).toBe(sub.requester.hmac);
  });

  it("その会社の今日の新しい依頼者が上限に達したら作らず、 止めた記録を残す", async () => {
    const { db, store, config } = await setup();
    await config.putCompany(companyConfig("sub1", { maxNewRequestersPerDay: 1 }), NOW);
    await person(store, "sub1", "11111");
    const second = await store.resolveRequester({ nowMs: NOW, platform: "discord", requesterId: "22222", companyId: "sub1" });
    expect(second).toEqual({ ok: false, reason: "new_requester_cap" });
    expect(db.prepare(`SELECT reason, stage, count FROM org_budget_refusals`).all()).toEqual([{ reason: "new_requester_cap", stage: "launch", count: 1 }]);
    // 翌日 (日本時間) はまた作れる。 来たことのある人は数に関わらず通る。
    expect((await store.resolveRequester({ nowMs: NOW + 86_400_000, platform: "discord", requesterId: "22222", companyId: "sub1" })).ok).toBe(true);
    expect((await store.resolveRequester({ nowMs: NOW, platform: "discord", requesterId: "11111", companyId: "sub1" })).ok).toBe(true);
  });

  it("新しい版の鍵を足したら、 来た人のひも付けを新しい版へ書き直す", async () => {
    const db = makeTestDb();
    const { store: oldStore } = await setup({ db, keys: [KEY1] });
    const before = await person(oldStore);
    const store = new PortOrgBudgetStore({ db: testDbPort(db), keyring: new RequesterHmacKeyring([KEY1, KEY2]), newId: sequentialIds() });
    expect(await store.syncKeyVersions(NOW)).toEqual([2]);
    const after = await person(store);
    expect(after.person.personId).toBe(before.person.personId);
    expect(after.requester.keyVersion).toBe(2);
    expect(db.prepare(`SELECT key_version, hmac FROM org_budget_person_links`).all()).toEqual([{ key_version: 2, hmac: after.requester.hmac }]);
  });

  it("照合すべき版の鍵が無い・鍵が無いときは受けない (fail-closed)", async () => {
    const db = makeTestDb();
    await setup({ db, keys: [KEY1] });
    await new OrgBudgetHmacKeysRepo(testDbPort(db)).setState(1, "retiring", NOW);
    const missingOld = new PortOrgBudgetStore({ db: testDbPort(db), keyring: new RequesterHmacKeyring([KEY2]) });
    await missingOld.syncKeyVersions(NOW);
    expect(await missingOld.resolveRequester({ nowMs: NOW, platform: "discord", requesterId: RAW_ID, companyId: "sub1" }))
      .toEqual({ ok: false, reason: "requester_key_unavailable" });
    const noKeys = new PortOrgBudgetStore({ db: testDbPort(db), keyring: null });
    expect((await noKeys.resolveRequester({ nowMs: NOW, platform: "discord", requesterId: RAW_ID, companyId: "sub1" })).ok).toBe(false);
  });

  it("廃止した版は照合しない (ひも付けを失った人は新しい依頼者)", async () => {
    const db = makeTestDb();
    const { store: v1 } = await setup({ db, keys: [KEY1] });
    const before = await person(v1);
    const keys = new OrgBudgetHmacKeysRepo(testDbPort(db));
    await keys.ensure(2, NOW);
    await keys.setState(1, "retired", NOW);
    const v2 = new PortOrgBudgetStore({ db: testDbPort(db), keyring: new RequesterHmacKeyring([KEY2]), newId: () => `new-${Math.random()}` });
    const after = await person(v2);
    expect(after.created).toBe(true);
    expect(after.person.personId).not.toBe(before.person.personId);
  });
});

describe("reserve / settle (予約と精算)", () => {
  it("予約は 3 段の日・月と人のセッションに予約中として載り、 精算で実額に置き換わる", async () => {
    const { db, store } = await setup();
    const { person: p, requester } = await person(store);
    const reserved = await store.reserve(consult(p.personId, { requester }));
    expect(reserved).toEqual({ ok: true, reservationId: expect.any(String), expiresAtMs: NOW + 30 * 60_000 });
    for (const [tier, kind, key] of [["org:anthropic", "day", "2026-12-09"], ["company:sub1", "month", "2026-12"], [`person:${p.personId}`, "session", "s1"]]) {
      expect(usageRow(db, tier!, kind!, key!)).toEqual({ sm: 0, st: 0, rm: 100_000, rt: 1 });
    }
    if (!reserved.ok) return;
    const usage = { ...emptyOrgKeyCallUsage(), inputTokens: 1000, outputTokens: 500 };
    const settled = await store.settle({ reservationId: reserved.reservationId, nowMs: NOW + 1000, model: "claude-opus-5-5", usage });
    expect(settled).toEqual({ ok: true, ledgerId: reserved.reservationId, microUsd: 1000 * 4 + 500 * 20, estimated: false });
    expect(usageRow(db, "org:anthropic", "month", "2026-12")).toEqual({ sm: 14_000, st: 1, rm: 0, rt: 0 });
    expect(db.prepare(`SELECT COUNT(*) AS n FROM org_budget_reservations`).get()).toEqual({ n: 0 });
    expect(db.prepare(`SELECT estimated, micro_usd, reserved_micro_usd, price_version, requester_hmac, input_tokens FROM org_budget_ledger`).get())
      .toEqual({ estimated: 0, micro_usd: 14_000, reserved_micro_usd: 100_000, price_version: priceTableVersion(), requester_hmac: requester.hmac, input_tokens: 1000 });
    expect(await store.settle({ reservationId: reserved.reservationId, nowMs: NOW, model: "claude-opus-5-5", usage })).toEqual({ ok: false, reason: "not_found" });
  });

  it("応答が無い・単価の無いモデルは見積もり額のまま estimated", async () => {
    const { db, store } = await setup();
    const { person: p } = await person(store);
    const a = await store.reserve(consult(p.personId));
    const b = await store.reserve(consult(p.personId));
    if (!a.ok || !b.ok) throw new Error("reservations must pass");
    expect(await store.settle({ reservationId: a.reservationId, nowMs: NOW, model: "claude-opus-5-5", usage: null })).toMatchObject({ microUsd: 100_000, estimated: true });
    expect(await store.settle({ reservationId: b.reservationId, nowMs: NOW, model: "unknown-model", usage: emptyOrgKeyCallUsage() })).toMatchObject({ microUsd: 100_000, estimated: true });
    expect(db.prepare(`SELECT SUM(estimated) AS n FROM org_budget_ledger`).get()).toEqual({ n: 2 });
  });

  it("上限を超える予約は通さず、 止めた記録を 1 時間に 1 行にまとめる", async () => {
    const { db, store, config } = await setup();
    const { person: p, requester } = await person(store);
    await config.putPersonOverride(p.personId, { day: budgetLimit(null, 2), session: NO_LIMIT }, NOW);
    expect((await store.reserve(consult(p.personId))).ok).toBe(true);
    expect((await store.reserve(consult(p.personId))).ok).toBe(true);
    const refused = await store.reserve(consult(p.personId, { requester }));
    expect(refused).toEqual({ ok: false, reason: "person_day", tierKey: `person:${p.personId}` });
    await store.reserve(consult(p.personId, { requester, nowMs: NOW + 60_000 }));
    expect(db.prepare(`SELECT reason, stage, count, requester_hmac, tier_key FROM org_budget_refusals`).all())
      .toEqual([{ reason: "person_day", stage: "call", count: 2, requester_hmac: requester.hmac, tier_key: `person:${p.personId}` }]);
    // 回数を取らない (ターンの途中の) 呼び出しは、 費用が残っていれば通る。
    expect((await store.reserve(consult(p.personId, { estimate: { microUsd: 1, turns: 0 } }))).ok).toBe(true);
  });

  it("会社・組織の段も予約中を含めて数える", async () => {
    const { store, config } = await setup();
    await config.putCompany(companyConfig("sub1", { month: budgetLimit(0.25, null) }), NOW);
    const { person: p } = await person(store);
    expect((await store.reserve(consult(p.personId))).ok).toBe(true);
    expect((await store.reserve(consult(p.personId))).ok).toBe(true);
    expect(await store.reserve(consult(p.personId))).toEqual({ ok: false, reason: "company_tier", tierKey: "company:sub1" });
  });

  it("停止スイッチ・必須の上限の欠け・見積もれない呼び出し・行の無い人は通さない", async () => {
    const { db, store } = await setup();
    const { person: p } = await person(store);
    expect(await store.reserve(consult(p.personId, { estimate: null }))).toMatchObject({ ok: false, reason: "uncountable" });
    expect(await store.reserve(consult("ghost"))).toMatchObject({ ok: false, reason: "uncountable" });
    await store.setStopped({ nowMs: NOW, stopped: true, reason: "test" });
    expect(await store.isStopped()).toBe(true);
    expect(await store.reserve(consult(p.personId))).toMatchObject({ ok: false, reason: "stopped" });
    await store.setStopped({ nowMs: NOW, stopped: false, reason: "test" });
    db.prepare(`DELETE FROM org_budget_limits WHERE tier_key = 'company:sub1'`).run();
    expect(await store.reserve(consult(p.personId))).toMatchObject({ ok: false, reason: "required_limit_missing" });
    expect(db.prepare(`SELECT COUNT(*) AS n FROM org_budget_reservations`).get()).toEqual({ n: 0 });
  });

  it("Cc 自身のワンショットは本社と自身の枠に入り、 人の段を使わせない (CC-OKB-INV-11)", async () => {
    const { db, store } = await setup();
    const self = await store.reserve({ ...consult("x"), launchKind: "self", subject: { kind: "self" }, sessionId: null });
    expect(self.ok).toBe(true);
    expect(usageRow(db, "company:hq", "day", "2026-12-09")).toMatchObject({ rm: 100_000 });
    expect(usageRow(db, "self", "month", "2026-12")).toMatchObject({ rm: 100_000 });
    await expect(store.reserve({ ...consult("x"), launchKind: "self" })).rejects.toThrow();
    await expect(store.reserve({ ...consult("x"), subject: { kind: "self" } })).rejects.toThrow();
    await expect(store.reserve({ ...consult("x"), sessionId: null })).rejects.toThrow();
  });

  it("日本時間の日をまたいだ予約は翌日の升目に入る", async () => {
    const { db, store } = await setup();
    const { person: p } = await person(store);
    await store.reserve(consult(p.personId, { nowMs: Date.parse("2026-12-09T15:00:00Z") }));
    expect(usageRow(db, `person:${p.personId}`, "day", "2026-12-10")).toMatchObject({ rm: 100_000 });
  });
});

describe("期限切れの予約と夜の照合", () => {
  it("期限を過ぎた予約は見積もり額のまま estimated で台帳へ移す", async () => {
    const { db, store } = await setup();
    const { person: p } = await person(store);
    await store.reserve(consult(p.personId, { ttlMs: 1000 }));
    await store.reserve(consult(p.personId, { ttlMs: 10_000 }));
    expect(await store.expireReservations(NOW + 999)).toEqual({ expired: 0 });
    expect(await store.expireReservations(NOW + 1000)).toEqual({ expired: 1 });
    expect(db.prepare(`SELECT micro_usd, turns, estimated, model FROM org_budget_ledger`).all()).toEqual([{ micro_usd: 100_000, turns: 1, estimated: 1, model: "claude-opus-5-5" }]);
    expect(usageRow(db, "org:anthropic", "day", "2026-12-09")).toEqual({ sm: 100_000, st: 1, rm: 100_000, rt: 1 });
  });

  it("集計を台帳と予約から作り直し、 食い違いを直す", async () => {
    const { db, store } = await setup();
    const { person: p } = await person(store);
    const a = await store.reserve(consult(p.personId));
    await store.reserve(consult(p.personId));
    if (!a.ok) throw new Error("must pass");
    await store.settle({ reservationId: a.reservationId, nowMs: NOW, model: "claude-opus-5-5", usage: { ...emptyOrgKeyCallUsage(), outputTokens: 100 } });
    expect(await store.reconcileUsage({ nowMs: NOW, sinceMs: NOW - 40 * 86_400_000 })).toEqual({ checked: 7, corrected: [] });

    db.prepare(`UPDATE org_budget_usage SET settled_micro_usd = 0 WHERE tier_key = 'org:anthropic' AND period_kind = 'month'`).run();
    db.prepare(`INSERT INTO org_budget_usage (tier_key, period_kind, period_key, settled_micro_usd, updated_at) VALUES ('company:sub1', 'day', '2026-12-08', 5, 0)`).run();
    db.prepare(`DELETE FROM org_budget_usage WHERE period_kind = 'session'`).run();
    const result = await store.reconcileUsage({ nowMs: NOW, sinceMs: NOW - 40 * 86_400_000 });
    expect(result.corrected).toEqual([
      { tierKey: "org:anthropic", periodKind: "month", periodKey: "2026-12" },
      { tierKey: "company:sub1", periodKind: "day", periodKey: "2026-12-08" },
      { tierKey: `person:${p.personId}`, periodKind: "session", periodKey: "s1" },
    ]);
    expect(usageRow(db, "org:anthropic", "month", "2026-12")).toEqual({ sm: 2000, st: 1, rm: 100_000, rt: 1 });
    expect(usageRow(db, "company:sub1", "day", "2026-12-08")).toEqual({ sm: 0, st: 0, rm: 0, rt: 0 });
    expect(usageRow(db, `person:${p.personId}`, "session", "s1")).toEqual({ sm: 2000, st: 1, rm: 100_000, rt: 1 });
  });

  it("照合の範囲より前の升目には触れない", async () => {
    const { db, store } = await setup();
    db.prepare(`INSERT INTO org_budget_usage (tier_key, period_kind, period_key, settled_micro_usd, updated_at) VALUES ('org:anthropic', 'month', '2025-01', 9, 0)`).run();
    expect(await store.reconcileUsage({ nowMs: NOW, sinceMs: NOW })).toEqual({ checked: 0, corrected: [] });
    expect(usageRow(db, "org:anthropic", "month", "2025-01")).toMatchObject({ sm: 9 });
  });
});

describe("並行 (§6.3、 口の書き込みのトランザクション = BEGIN IMMEDIATE)", () => {
  function fileDb(path: string): Database.Database {
    const db = new Database(path);
    applyMigrations(db);
    registerCleanup(() => db.close());
    return db;
  }

  it("ほかの接続が書き込みのトランザクションを持つ間、 予約は合計を読む前に待つ (割り込んで読まない)", async () => {
    const path = join(makeTestDir("org-budget-lock-"), "cc.db");
    const { store: first } = await setup({ db: fileDb(path) });
    const { person: p } = await person(first);
    const holder = fileDb(path);
    const contender = fileDb(path);
    contender.pragma("busy_timeout = 0");
    const second = new PortOrgBudgetStore({ db: testDbPort(contender), keyring: null });
    holder.exec("BEGIN IMMEDIATE");
    await expect(second.reserve(consult(p.personId))).rejects.toThrow(/locked|busy/i);
    holder.exec("COMMIT");
    expect((await second.reserve(consult(p.personId))).ok).toBe(true);
  });

  it("2 つの接続から交互に予約しても、 互いの予約を数えて上限を超えない", async () => {
    const path = join(makeTestDir("org-budget-alt-"), "cc.db");
    const { store: a, config } = await setup({ db: fileDb(path) });
    const { person: p } = await person(a);
    await config.putPersonOverride(p.personId, { day: budgetLimit(null, 5), session: NO_LIMIT }, NOW);
    const b = new PortOrgBudgetStore({ db: testDbPort(fileDb(path)), keyring: null });
    const results = [];
    for (let i = 0; i < 10; i += 1) results.push(await (i % 2 === 0 ? a : b).reserve(consult(p.personId)));
    expect(results.filter((result) => result.ok)).toHaveLength(5);
  });

  it("同じ口に並べて出した予約も 1 本ずつ通り、 上限を超えない", async () => {
    const { store, config } = await setup();
    const { person: p } = await person(store);
    await config.putPersonOverride(p.personId, { day: budgetLimit(null, 5), session: NO_LIMIT }, NOW);
    const results = await Promise.all(Array.from({ length: 12 }, () => store.reserve(consult(p.personId))));
    expect(results.filter((result) => result.ok)).toHaveLength(5);
  });

  it("2 つのプロセスが同時に予約しても、 通った数は上限ちょうど", async () => {
    const dir = makeTestDir("org-budget-race-");
    const path = join(dir, "cc.db");
    const { store, config } = await setup({ db: fileDb(path) });
    const { person: p } = await person(store);
    await config.putPersonOverride(p.personId, { day: budgetLimit(null, 30), month: budgetLimit(1000, null), session: NO_LIMIT }, NOW);
    const goFile = join(dir, "go");
    const tsxLoader = pathToFileURL(createRequire(import.meta.url).resolve("tsx")).href;
    const script = resolve("tests/helpers/org-budget-reserve-race.ts");
    const run = () => new Promise<{ ok: number; refused: number }>((done, fail) => {
      const child = spawn(process.execPath, ["--import", tsxLoader, script, path, p.personId, "25", goFile], { windowsHide: true, stdio: ["ignore", "pipe", "pipe"] });
      let out = "";
      let err = "";
      child.stdout.on("data", (chunk) => { out += chunk; });
      child.stderr.on("data", (chunk) => { err += chunk; });
      child.on("error", fail);
      child.on("exit", (code) => (code === 0 ? done(JSON.parse(out)) : fail(new Error(`child exited ${code}: ${err}`))));
    });
    const children = [run(), run()];
    // 2 つが DB を開いて待つ時間を取ってから合図する。
    await new Promise((wait) => setTimeout(wait, 1500));
    writeFileSync(goFile, "go");
    const [x, y] = await Promise.all(children);
    expect(x!.ok + y!.ok).toBe(30);
    expect(x!.refused + y!.refused).toBe(20);
  }, 60_000);
});
