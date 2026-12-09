/**
 * 本人から残りを聞かれた持ち主が、 その人の行を ID で探す口 (findPeopleByRequester) を確かめる。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.2・§10.2・§12 (D7)
 */
import type Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { budgetLimit } from "./budget-amount.js";
import { RequesterHmacKeyring } from "./requester-hmac.js";
import { SqliteOrgBudgetAdmin } from "./sqlite-org-budget-admin.js";
import { SqliteOrgBudgetStore } from "./sqlite-org-budget-store.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");
const DISCORD_ID = "123456789012345678";
const OTHER_ID = "876543210987654321";
const KEY1 = { version: 1, key: Buffer.alloc(32, 7) };
const KEY2 = { version: 2, key: Buffer.alloc(32, 9) };
const SUBSIDIARIES = [{ id: "sub1", name: "子会社A" }, { id: "sub2", name: "子会社B" }];

function sequentialIds(prefix: string): () => string {
  let n = 0;
  return () => `${prefix}-${++n}`;
}

function setup(keys: Array<{ version: number; key: Buffer }> = [KEY1]) {
  const db = makeTestDb();
  const keyring = new RequesterHmacKeyring(keys);
  const store = new SqliteOrgBudgetStore({ db, keyring, newId: sequentialIds("s") });
  store.syncKeyVersions(NOW);
  const admin = new SqliteOrgBudgetAdmin({ db, keyring: () => keyring, subsidiaries: () => SUBSIDIARIES, newId: sequentialIds("a") });
  return { db, store, admin };
}

async function newPerson(store: SqliteOrgBudgetStore, requesterId: string, companyId: string): Promise<string> {
  const resolved = await store.resolveRequester({ nowMs: NOW, platform: "discord", requesterId, companyId });
  if (!resolved.ok) throw new Error(resolved.reason);
  return resolved.person.personId;
}

/** org_budget_* の全部の表の全部の値 (探す前と後で変わらないこと・生の ID が無いことを見る)。 */
function dumpAll(db: Database.Database): string {
  const tables = db.prepare(`SELECT name FROM sqlite_master WHERE type = 'table' AND name LIKE 'org_budget_%' ORDER BY name`).all() as Array<{ name: string }>;
  return tables.map(({ name }) => `${name}:${JSON.stringify(db.prepare(`SELECT * FROM ${name}`).all())}`).join("\n");
}

describe("SqliteOrgBudgetAdmin.findPeopleByRequester (§7.2・D7)", () => {
  it("ID にひも付いた行を、 解決した上限と使用を添えて返す", async () => {
    const { admin, store } = setup();
    await admin.putOrg({ nowMs: NOW, reason: "", config: orgConfig({ month: budgetLimit(100, null) }) });
    await admin.putCompany({ nowMs: NOW, reason: "", config: companyConfig("sub1", { month: budgetLimit(50, null) }) });
    const personId = await newPerson(store, DISCORD_ID, "sub1");
    await newPerson(store, OTHER_ID, "sub1");
    const result = await admin.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: DISCORD_ID });
    expect(result).toMatchObject({ ok: true, missingVersions: [] });
    if (!result.ok) throw new Error("not ok");
    expect(result.people.map((person) => person.id)).toEqual([personId]);
    const [person] = result.people;
    expect(person).toMatchObject({ companyId: "sub1", verified: false, linkCount: 1 });
    expect(person?.limits.month.microUsd).not.toBeNull();
    expect(person?.usage.day.settled).toEqual({ microUsd: 0, turns: 0 });
  });

  it("会社ごとに分かれた行は全部返す", async () => {
    const { admin, store } = setup();
    const a = await newPerson(store, DISCORD_ID, "sub1");
    const b = await newPerson(store, DISCORD_ID, "sub2");
    const result = await admin.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: DISCORD_ID });
    if (!result.ok) throw new Error("not ok");
    expect(result.people.map((person) => person.id).sort()).toEqual([a, b].sort());
  });

  it("前の版の鍵で書いた行も、 全部の版で照らし合わせて見つける (§10.2)", async () => {
    const db = makeTestDb();
    const old = new RequesterHmacKeyring([KEY1]);
    const oldStore = new SqliteOrgBudgetStore({ db, keyring: old, newId: sequentialIds("s") });
    oldStore.syncKeyVersions(NOW);
    const personId = await newPerson(oldStore, DISCORD_ID, "sub1");
    // 新しい版を足した管制 (書き込みは v2、 照合は v1 と v2)。
    const both = new RequesterHmacKeyring([KEY1, KEY2]);
    new SqliteOrgBudgetStore({ db, keyring: both }).syncKeyVersions(NOW);
    const admin = new SqliteOrgBudgetAdmin({ db, keyring: () => both, subsidiaries: () => SUBSIDIARIES });
    const result = await admin.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: DISCORD_ID });
    if (!result.ok) throw new Error("not ok");
    expect(result.people.map((person) => person.id)).toEqual([personId]);
  });

  it("照合すべき版の鍵が読み込まれていなければ、 その版を missingVersions で示す (見つからない = 無い、 と言い切らない)", async () => {
    const { db } = setup([KEY1, KEY2]);
    const onlyOne = new RequesterHmacKeyring([KEY1]);
    const admin = new SqliteOrgBudgetAdmin({ db, keyring: () => onlyOne, subsidiaries: () => SUBSIDIARIES });
    const result = await admin.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: DISCORD_ID });
    expect(result).toEqual({ ok: true, people: [], missingVersions: [2] });
  });

  it("見つからなければ空、 ID の形が違えば invalid_requester_id、 鍵が無ければ requester_key_unavailable", async () => {
    const { admin, db } = setup();
    expect(await admin.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: DISCORD_ID })).toEqual({ ok: true, people: [], missingVersions: [] });
    expect(await admin.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: "abc" })).toEqual({ ok: false, error: "invalid_requester_id" });
    const keyless = new SqliteOrgBudgetAdmin({ db, keyring: () => null, subsidiaries: () => SUBSIDIARIES });
    expect(await keyless.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: DISCORD_ID })).toEqual({ ok: false, error: "requester_key_unavailable" });
  });

  it("探すだけで、 表にも管理の記録にも何も書かず、 生の ID を残さない (CC-OKB-INV-07)", async () => {
    const { admin, store, db } = setup();
    await newPerson(store, DISCORD_ID, "sub1");
    const before = dumpAll(db);
    await admin.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: DISCORD_ID });
    await admin.findPeopleByRequester({ nowMs: NOW, platform: "discord", requesterId: OTHER_ID });
    const after = dumpAll(db);
    expect(after).toBe(before);
    expect(after).not.toContain(DISCORD_ID);
    expect(after).not.toContain(OTHER_ID);
  });
});
