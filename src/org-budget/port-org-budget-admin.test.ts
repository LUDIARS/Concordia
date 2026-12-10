import type Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { OrgBudgetUsageRepo } from "../db/org-budget-usage-repo.js";
import { budgetLimit, NO_LIMIT } from "./budget-amount.js";
import { RequesterHmacKeyring } from "./requester-hmac.js";
import { PortOrgBudgetAdmin } from "./port-org-budget-admin.js";
import { PortOrgBudgetStore } from "./port-org-budget-store.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");
const DISCORD_ID = "123456789012345678";
const SLACK_ID = "U0123ABCDEF";
const KEY1 = { version: 1, key: Buffer.alloc(32, 7) };
const KEY2 = { version: 2, key: Buffer.alloc(32, 9) };

function sequentialIds(prefix: string): () => string {
  let n = 0;
  return () => `${prefix}-${++n}`;
}

async function setup(options: { keys?: Array<{ version: number; key: Buffer }> | null } = {}) {
  const db = makeTestDb();
  const port = testDbPort(db);
  const keyring = options.keys === null ? null : new RequesterHmacKeyring(options.keys ?? [KEY1]);
  const store = new PortOrgBudgetStore({ db: port, keyring, newId: sequentialIds("s") });
  await store.syncKeyVersions(NOW);
  const admin = new PortOrgBudgetAdmin({
    db: port, keyring: () => keyring, subsidiaries: async () => [{ id: "sub1", name: "子会社A" }, { id: "sub2", name: "子会社B" }], newId: sequentialIds("a"),
  });
  return { db, store, admin, keyring };
}

/** DB の全部の表の全部の値を 1 つの文字列にする (生の ID が残っていないかを見る)。 */
function dumpAll(db: Database.Database): string {
  const tables = db.prepare(`SELECT name FROM sqlite_master WHERE type = 'table' AND name LIKE 'org_budget_%'`).all() as Array<{ name: string }>;
  return tables.map(({ name }) => JSON.stringify(db.prepare(`SELECT * FROM ${name}`).all())).join("\n");
}

function logActions(db: Database.Database): string[] {
  return (db.prepare(`SELECT action FROM org_budget_admin_log ORDER BY id`).all() as Array<{ action: string }>).map((row) => row.action);
}

async function newPerson(store: PortOrgBudgetStore, requesterId = DISCORD_ID, platform: "discord" | "slack" = "discord", companyId = "sub1") {
  const resolved = await store.resolveRequester({ nowMs: NOW, platform, requesterId, companyId });
  if (!resolved.ok) throw new Error(resolved.reason);
  return resolved.person.personId;
}

describe("PortOrgBudgetAdmin — 上限の保存", () => {
  it("組織の段を保存し、 管理の記録に前後の値と理由を残す", async () => {
    const { admin, db } = await setup();
    const result = await admin.putOrg({ nowMs: NOW, reason: "初期設定", config: orgConfig({ month: budgetLimit(100, null), reserveMicroUsd: 10_000_000 }) });
    expect(result).toEqual({ ok: true });
    const [org] = await admin.orgs(NOW);
    expect(org?.config?.month.microUsd).toBe(100_000_000);
    expect(org?.reserveIssue).toBeNull();
    const row = db.prepare(`SELECT * FROM org_budget_admin_log`).get() as { action: string; target: string; before_json: string | null; after_json: string; reason: string };
    expect(row).toMatchObject({ action: "org.put", target: "org:anthropic", before_json: null, reason: "初期設定" });
    expect(JSON.parse(row.after_json).month.microUsd).toBe(100_000_000);
  });

  it("組織の段の月が無い・負の値は保存しない", async () => {
    const { admin } = await setup();
    const missing = await admin.putOrg({ nowMs: NOW, reason: "", config: orgConfig({ month: NO_LIMIT }) });
    expect(missing).toMatchObject({ ok: false, error: "invalid_config", issues: [{ code: "org_month_missing" }] });
    const negative = await admin.putOrg({ nowMs: NOW, reason: "", config: orgConfig({ reserveMicroUsd: -1 }) });
    expect(negative).toMatchObject({ ok: false, error: "invalid_config", issues: [{ code: "invalid_value" }] });
    expect((await admin.orgs(NOW))[0]?.config).toBeNull();
  });

  it("子会社の上限の合計 + 取り置きが組織の月を超える保存は断る (CC-OKB-INV-04、 checkOrgReserve)", async () => {
    const { admin, db } = await setup();
    await admin.putOrg({ nowMs: NOW, reason: "", config: orgConfig({ month: budgetLimit(100, null), reserveMicroUsd: 30_000_000 }) });
    expect(await admin.putCompany({ nowMs: NOW, reason: "", config: companyConfig("sub1", { month: budgetLimit(50, null) }) })).toEqual({ ok: true });
    const over = await admin.putCompany({ nowMs: NOW, reason: "", config: companyConfig("sub2", { month: budgetLimit(30, null) }) });
    expect(over).toMatchObject({ ok: false, error: "invalid_config", issues: [{ code: "reserve_exceeded", vendor: "anthropic" }] });
    // 取り置きを増やして超える組織の段の保存も断る。
    const reserve = await admin.putOrg({ nowMs: NOW, reason: "", config: orgConfig({ month: budgetLimit(100, null), reserveMicroUsd: 60_000_000 }) });
    expect(reserve).toMatchObject({ ok: false, issues: [{ code: "reserve_exceeded" }] });
    expect(logActions(db)).toEqual(["org.put", "company.put"]);
  });

  it("子会社の会社の段は月が必須。 本社は任意。 知らない会社は断る", async () => {
    const { admin } = await setup();
    expect(await admin.putCompany({ nowMs: NOW, reason: "", config: companyConfig("sub1", { month: NO_LIMIT }) }))
      .toMatchObject({ ok: false, issues: [{ code: "company_month_missing", companyId: "sub1" }] });
    expect(await admin.putCompany({ nowMs: NOW, reason: "", config: companyConfig("hq", { month: NO_LIMIT }) })).toEqual({ ok: true });
    expect(await admin.putCompany({ nowMs: NOW, reason: "", config: companyConfig("nope") })).toEqual({ ok: false, error: "company_not_found" });
    const companies = await admin.companies(NOW);
    expect(companies.map((company) => [company.companyId, company.name, company.requiredMissing])).toEqual([
      ["hq", "本社", false], ["sub1", "子会社A", true], ["sub2", "子会社B", true],
    ]);
  });

  it("人の既定が会社の上限を超える保存は断る", async () => {
    const { admin } = await setup();
    const result = await admin.putCompany({
      nowMs: NOW, reason: "",
      config: companyConfig("sub1", { month: budgetLimit(20, null), verifiedPerson: { day: NO_LIMIT, month: budgetLimit(30, 300) } }),
    });
    expect(result).toMatchObject({ ok: false, issues: [{ code: "person_default_exceeds_company", which: "verified", period: "month" }] });
  });
});

describe("PortOrgBudgetAdmin — 人の行", () => {
  it("人ごとの上書きと確認済みへの引き上げ。 上限は解決した値で返す", async () => {
    const { admin, store } = await setup();
    const personId = await newPerson(store);
    let [view] = (await admin.people({ nowMs: NOW, companyId: "sub1", limit: 10, offset: 0 })).rows;
    expect(view).toMatchObject({ id: personId, verified: false, linkCount: 1 });
    expect(view?.limits.month.microUsd).toBe(5_000_000);
    expect(await admin.putPersonLimits({ nowMs: NOW, personId, reason: "確かめた", patch: { verified: true, displayName: "山田" } })).toEqual({ ok: true });
    [view] = (await admin.people({ nowMs: NOW, companyId: null, limit: 10, offset: 0 })).rows;
    expect(view).toMatchObject({ verified: true, displayName: "山田" });
    expect(view?.limits.month.microUsd).toBe(30_000_000);
    await admin.putPersonLimits({ nowMs: NOW, personId, reason: "", patch: { override: { day: budgetLimit(2, null) } } });
    [view] = (await admin.people({ nowMs: NOW, companyId: null, limit: 10, offset: 0 })).rows;
    expect(view?.limits.day.microUsd).toBe(2_000_000);
    expect(await admin.putPersonLimits({ nowMs: NOW, personId, reason: "", patch: { override: { month: NO_LIMIT } } }))
      .toMatchObject({ ok: false, error: "invalid_config" });
    expect(await admin.putPersonLimits({ nowMs: NOW, personId: "missing", reason: "", patch: { verified: true } })).toEqual({ ok: false, error: "person_not_found" });
  });

  it("管理の記録に表示名を書かない (変えたかどうかだけ)", async () => {
    const { admin, store, db } = await setup();
    const personId = await newPerson(store);
    await admin.putPersonLimits({ nowMs: NOW, personId, reason: "", patch: { displayName: "山田太郎" } });
    const log = db.prepare(`SELECT * FROM org_budget_admin_log`).get() as { target: string; after_json: string };
    expect(log.target).toBe(`person:${personId}`);
    expect(log.after_json).not.toContain("山田太郎");
    expect(JSON.parse(log.after_json).displayNameChanged).toBe(true);
  });

  it("ひも付けを足すと HMAC だけを保存し、 表のどこにも生の ID を残さない (CC-OKB-INV-07)", async () => {
    const { admin, store, db } = await setup();
    const personId = await newPerson(store);
    const added = await admin.addLink({ nowMs: NOW, personId, platform: "slack", requesterId: SLACK_ID, reason: "同じ人" });
    expect(added).toMatchObject({ ok: true });
    const links = await admin.personLinks(personId);
    expect(links?.map((link) => link.platform).sort()).toEqual(["discord", "slack"]);
    expect(dumpAll(db)).not.toContain(SLACK_ID);
    expect(dumpAll(db)).not.toContain(DISCORD_ID);
    // 同じ会社で既にひも付いた ID は足さない。
    expect(await admin.addLink({ nowMs: NOW, personId, platform: "discord", requesterId: DISCORD_ID, reason: "" })).toEqual({ ok: false, error: "already_linked" });
    expect(await admin.addLink({ nowMs: NOW, personId, platform: "discord", requesterId: "abc", reason: "" })).toEqual({ ok: false, error: "invalid_requester_id" });
  });

  it("鍵が無ければひも付けを足さない (fail-closed)", async () => {
    const { db } = await setup();
    db.prepare(`INSERT INTO org_budget_people (id, company_id, display_name, verified, created_at, created_day, last_used_at) VALUES ('p', 'sub1', '', 0, 1, '2026-12-09', 1)`).run();
    const admin = new PortOrgBudgetAdmin({ db: testDbPort(db), keyring: () => null, subsidiaries: async () => [] });
    expect(await admin.addLink({ nowMs: NOW, personId: "p", platform: "slack", requesterId: SLACK_ID, reason: "" }))
      .toEqual({ ok: false, error: "requester_key_unavailable" });
  });

  it("行をまとめると、 ひも付け・使用・台帳の枠が残る行へ移り、 次の受付は残った行を引く", async () => {
    const { admin, store, db } = await setup();
    const config = { org: orgConfig({ month: budgetLimit(100, null) }), company: companyConfig("sub1", { month: budgetLimit(50, null) }) };
    await admin.putOrg({ nowMs: NOW, reason: "", config: config.org });
    await admin.putCompany({ nowMs: NOW, reason: "", config: config.company });
    const discordPerson = await newPerson(store);
    const slackPerson = await newPerson(store, SLACK_ID, "slack");
    const reserved = await store.reserve({
      nowMs: NOW, launchKind: "consult", vendor: "anthropic", model: "claude-opus-5-5", subject: { kind: "person", personId: slackPerson, companyId: "sub1" },
      sessionId: "s1", estimate: { microUsd: 100_000, turns: 1 }, requester: null,
    });
    if (!reserved.ok) throw new Error(reserved.reason);
    await store.settle({ reservationId: reserved.reservationId, nowMs: NOW, model: "claude-opus-5-5", usage: null });

    expect(await admin.merge({ nowMs: NOW, from: slackPerson, into: discordPerson, reason: "同じ人" })).toEqual({ ok: true });
    expect((await admin.personLinks(discordPerson))?.length).toBe(2);
    expect(await admin.personLinks(slackPerson)).toBeNull();
    const usage = new OrgBudgetUsageRepo(testDbPort(db));
    expect((await usage.get({ tierKey: `person:${discordPerson}`, periodKind: "month", periodKey: "2026-12" })).settled.microUsd).toBe(100_000);
    expect((await usage.get({ tierKey: `person:${slackPerson}`, periodKind: "month", periodKey: "2026-12" })).settled.microUsd).toBe(0);
    // 夜の照合でも食い違わない (台帳の枠も移っている)。
    expect((await store.reconcileUsage({ nowMs: NOW, sinceMs: NOW })).corrected).toEqual([]);
    const again = await store.resolveRequester({ nowMs: NOW, platform: "slack", requesterId: SLACK_ID, companyId: "sub1" });
    expect(again).toMatchObject({ ok: true, created: false, person: { personId: discordPerson } });
    expect(logActions(db).at(-1)).toBe("person.merge");
  });

  it("会社をまたいでまとめない・同じ行はまとめない", async () => {
    const { admin, store } = await setup();
    const a = await newPerson(store);
    const b = await newPerson(store, SLACK_ID, "slack", "sub2");
    expect(await admin.merge({ nowMs: NOW, from: b, into: a, reason: "" })).toEqual({ ok: false, error: "merge_company_mismatch" });
    expect(await admin.merge({ nowMs: NOW, from: a, into: a, reason: "" })).toEqual({ ok: false, error: "merge_same_person" });
  });

  it("ひも付けを新しい行へ分ける。 最後のひも付けは分けない", async () => {
    const { admin, store } = await setup();
    const personId = await newPerson(store);
    await admin.addLink({ nowMs: NOW, personId, platform: "slack", requesterId: SLACK_ID, reason: "" });
    const links = (await admin.personLinks(personId))!;
    const slackLink = links.find((link) => link.platform === "slack")!;
    const split = await admin.splitLink({ nowMs: NOW, personId, linkId: slackLink.id, reason: "別の人だった" });
    if (!split.ok) throw new Error(split.error);
    expect((await admin.personLinks(split.personId))?.map((link) => link.id)).toEqual([slackLink.id]);
    expect(await admin.splitLink({ nowMs: NOW, personId: split.personId, linkId: slackLink.id, reason: "" })).toEqual({ ok: false, error: "last_link" });
    const again = await store.resolveRequester({ nowMs: NOW, platform: "slack", requesterId: SLACK_ID, companyId: "sub1" });
    expect(again).toMatchObject({ ok: true, created: false, person: { personId: split.personId, verified: false } });
  });

  it("ひも付けを外す", async () => {
    const { admin, store } = await setup();
    const personId = await newPerson(store);
    const [link] = (await admin.personLinks(personId))!;
    expect(await admin.removeLink({ nowMs: NOW, personId, linkId: "x", reason: "" })).toEqual({ ok: false, error: "link_not_found" });
    expect(await admin.removeLink({ nowMs: NOW, personId, linkId: link!.id, reason: "" })).toEqual({ ok: true });
    expect(await admin.personLinks(personId)).toEqual([]);
  });
});

describe("PortOrgBudgetAdmin — 停止スイッチと鍵の版", () => {
  it("停止スイッチを入れると保存の口も止まったと読む", async () => {
    const { admin, store, db } = await setup();
    expect(await admin.stop()).toMatchObject({ stopped: false });
    await admin.putStop({ nowMs: NOW, stopped: true, reason: "点検" });
    expect(await admin.stop()).toEqual({ stopped: true, reason: "点検", updatedAt: NOW });
    expect(await store.isStopped()).toBe(true);
    expect(logActions(db)).toEqual(["stop.put"]);
  });

  it("鍵の版: 状態を返し鍵の値は返さない。 足す・漏えい・廃止の移り方を守る", async () => {
    const { admin, store } = await setup({ keys: [KEY1, KEY2] });
    await newPerson(store);
    const before = await admin.hmacKeys();
    expect(JSON.stringify(before)).not.toContain(KEY1.key.toString("base64"));
    expect(before.keys.map((key) => [key.version, key.state, key.loaded])).toEqual([[1, "active", true], [2, "active", true]]);
    expect(before.writeVersion).toBe(2);

    expect(await admin.setHmacKeyState({ nowMs: NOW, version: 2, state: "leaked", reason: "漏えい", force: false })).toEqual({ ok: true });
    expect((await admin.hmacKeys()).writeVersion).toBe(1);
    expect(await admin.setHmacKeyState({ nowMs: NOW, version: 2, state: "active", reason: "", force: false })).toEqual({ ok: false, error: "invalid_key_transition" });
    // ひも付けが残る版は force なしでは廃止しない。
    const inUse = (await admin.hmacKeys()).keys.find((key) => key.linkCount > 0)!;
    expect(await admin.setHmacKeyState({ nowMs: NOW, version: inUse.version, state: "retired", reason: "", force: false })).toEqual({ ok: false, error: "key_version_in_use" });
    expect(await admin.setHmacKeyState({ nowMs: NOW, version: 9, state: "active", reason: "", force: false })).toEqual({ ok: false, error: "key_not_loaded" });
    expect(await admin.setHmacKeyState({ nowMs: NOW, version: 9, state: "leaked", reason: "", force: false })).toEqual({ ok: false, error: "key_version_not_found" });
  });
});
