import type Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../../tests/helpers/db.js";
import { companyConfig, orgConfig } from "../../../tests/helpers/org-budget-fixtures.js";
import { OrgBudgetConfigRepo } from "../../db/org-budget-config-repo.js";
import { OrgBudgetSessionsRepo } from "../../db/org-budget-sessions-repo.js";
import { SessionsRepo } from "../../db/sessions-repo.js";
import { budgetLimit } from "../../org-budget/budget-amount.js";
import { RequesterHmacKeyring } from "../../org-budget/requester-hmac.js";
import { PortOrgBudgetStore } from "../../org-budget/port-org-budget-store.js";
import { VendorUserIdKey } from "../../org-budget/vendor-user-id.js";
import { ConsultBudget } from "./consult-api-budget.js";
import { allowanceLadder, consultCallPrice } from "./consult-api-call-estimate.js";
import { OrgBudgetConsultMeter, orgKeyCallUsageOf } from "./consult-api-meter.js";
import { registerConsultApiSession } from "./consult-api-session.js";
import { emptyUsage, type ConsultCallPlan } from "./consult-api-types.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");
const RAW_ID = "123456789012345678";
const MODEL = "claude-opus-5-5";

async function setup(options: { vendorKey?: boolean; onSettled?: () => void } = {}) {
  const db = makeTestDb();
  const port = testDbPort(db);
  let n = 0;
  const store = new PortOrgBudgetStore({ db: port, keyring: new RequesterHmacKeyring([{ version: 1, key: Buffer.alloc(32, 7) }]), newId: () => `id-${++n}` });
  await store.syncKeyVersions(NOW);
  const config = new OrgBudgetConfigRepo(port);
  await config.putOrg(orgConfig({ month: budgetLimit(100, null), reserveMicroUsd: 10_000_000 }), NOW);
  await config.putCompany(companyConfig("sub1", { month: budgetLimit(50, null) }), NOW);
  const warnings: string[] = [];
  const budget = new ConsultBudget({
    store,
    sessions: new OrgBudgetSessionsRepo(port),
    vendorUserIds: options.vendorKey === false ? null : new VendorUserIdKey(Buffer.alloc(32, 3)),
    log: { warn: (message) => { warnings.push(message); } },
    nowMs: () => NOW,
    ...(options.onSettled ? { onSettled: options.onSettled } : {}),
  });
  return { db, store, config, budget, warnings };
}

const launch = { platform: "discord" as const, requesterId: RAW_ID, subsidiaryId: "sub1", vendor: "anthropic" as const, model: MODEL, blocked: false };

function plan(overrides: Partial<ConsultCallPlan> = {}): ConsultCallPlan {
  return {
    parts: [{ kind: "text", text: "質問".repeat(100) }], maxOutputTokens: 16_000, webSearchUses: 5,
    webFetch: { uses: 5, maxContentTokens: 10_000 }, reducible: true, ...overrides,
  };
}

async function openMeter(budget: ConsultBudget) {
  const opened = await budget.openTurn({ ...launch, sessionId: "s1" });
  if (!opened.ok) throw new Error(`turn not opened: ${opened.reason}`);
  return opened.turn;
}

function refusals(db: Database.Database) {
  return db.prepare("SELECT reason, stage, requester_hmac, company_id FROM org_budget_refusals ORDER BY id").all() as Array<{ reason: string; stage: string; requester_hmac: string; company_id: string }>;
}

function ledger(db: Database.Database) {
  return db.prepare("SELECT micro_usd, turns, reserved_micro_usd, estimated, model, input_tokens, cache_write_5m_tokens, cache_write_1h_tokens FROM org_budget_ledger ORDER BY at, id").all() as Array<Record<string, number | string>>;
}

describe("consultCallPrice / allowanceLadder (見積もりの単価と道具の段)", () => {
  it("Anthropic は切り替え先を含めて高い方の単価、 1 時間の書き込みは 5 分にそろえる。 OpenAI は単価表が空なので null", () => {
    const price = consultCallPrice("anthropic", MODEL)!;
    expect(price).toMatchObject({ inputPerMtok: 5, outputPerMtok: 25, cacheWrite5mPerMtok: 6.25, cacheWrite1hPerMtok: 6.25, webSearchUsdPerCall: 0.01 });
    expect(consultCallPrice("anthropic", "unknown-model")).toBeNull();
    expect(consultCallPrice("openai", "gpt-5.5")).toBeNull();
  });

  it("道具の回数を半分ずつ減らし、 最後は (0, 0)", () => {
    expect(allowanceLadder({ webSearch: 5, webFetch: 5 })).toEqual([
      { webSearch: 5, webFetch: 5 }, { webSearch: 2, webFetch: 2 }, { webSearch: 1, webFetch: 1 }, { webSearch: 1, webFetch: 0 }, { webSearch: 0, webFetch: 0 },
    ]);
    expect(allowanceLadder({ webSearch: 5, webFetch: 0 })).toEqual([
      { webSearch: 5, webFetch: 0 }, { webSearch: 2, webFetch: 0 }, { webSearch: 1, webFetch: 0 }, { webSearch: 0, webFetch: 0 },
    ]);
    expect(allowanceLadder({ webSearch: 0, webFetch: 0 })).toEqual([{ webSearch: 0, webFetch: 0 }]);
  });

  it("応答の usage を精算の形にする (1 時間の内訳が無ければ 5 分)", () => {
    expect(orgKeyCallUsageOf({ ...emptyUsage(), cacheWriteTokens: 10, cacheWrite1hTokens: 4, inputTokens: 1 }))
      .toMatchObject({ inputTokens: 1, cacheWrite5mTokens: 6, cacheWrite1hTokens: 4 });
    expect(orgKeyCallUsageOf({ ...emptyUsage(), cacheWriteTokens: 10 })).toMatchObject({ cacheWrite5mTokens: 10, cacheWrite1hTokens: 0 });
  });
});

describe("OrgBudgetConsultMeter (呼び出しごとの予約と精算)", () => {
  it("新しい依頼者の低い既定 (日 1 USD) に収まるよう、 ターンの最初の予約だけ道具の回数を減らす。 回数は最初の予約で 1 回分", async () => {
    const { db, budget } = await setup();
    const { meter } = await openMeter(budget);
    const first = await meter.reserve(plan());
    expect(first).toMatchObject({ ok: true });
    if (!first.ok) return;
    expect(first.webSearchUses + first.webFetchUses).toBeLessThan(10);
    expect(first.webSearchUses).toBeGreaterThanOrEqual(0);
    const reserved = db.prepare("SELECT micro_usd, turns FROM org_budget_reservations").get() as { micro_usd: number; turns: number };
    expect(reserved.micro_usd).toBeLessThanOrEqual(1_000_000);
    expect(reserved.turns).toBe(1);
    await meter.settle(first.ticket, { usage: { ...emptyUsage(), inputTokens: 1000, outputTokens: 100, requests: 1 }, model: MODEL });
    const second = await meter.reserve(plan({ reducible: false, webSearchUses: first.webSearchUses, webFetch: first.webFetchUses > 0 ? { uses: first.webFetchUses, maxContentTokens: 10_000 } : null }));
    expect(second.ok).toBe(true);
    if (second.ok) await meter.settle(second.ticket, { usage: null, model: MODEL });
    const rows = ledger(db);
    expect(rows).toHaveLength(2);
    // 実額は 1,000 × 4 + 100 × 20 = 6,000 micro-USD (Opus 5.5)。
    expect(rows[0]).toMatchObject({ micro_usd: 6000, turns: 1, estimated: 0 });
    expect(rows[1]).toMatchObject({ turns: 0, estimated: 1 });
    expect(rows[1]!.micro_usd).toBe(rows[1]!.reserved_micro_usd);
  });

  it("減らさない予約 (ターンの途中) は、 収まらなければそのまま断られ、 止めた記録が残る", async () => {
    const { db, budget } = await setup();
    const { meter } = await openMeter(budget);
    const refused = await meter.reserve(plan({ reducible: false }));
    expect(refused).toEqual({ ok: false, reason: "person_day" });
    expect(refusals(db)).toEqual([expect.objectContaining({ reason: "person_day", stage: "call", company_id: "sub1" })]);
    expect(JSON.stringify(refusals(db))).not.toContain(RAW_ID);
  });

  it("見積もれない呼び出し (道具の回数に上限が無い・単価が無い) は予約が通らない", async () => {
    const { db, config, budget } = await setup();
    await config.putOrg(orgConfig({ month: budgetLimit(100, null) }, "openai"), NOW);
    const { meter } = await openMeter(budget);
    expect(await meter.reserve(plan({ unbounded: true }))).toEqual({ ok: false, reason: "uncountable" });
    const openai = await budget.openTurn({ ...launch, sessionId: "s2", vendor: "openai", model: "gpt-5.5" });
    if (!openai.ok) throw new Error("not opened");
    expect(await openai.turn.meter.reserve(plan({ webSearchUses: 0, webFetch: null }))).toEqual({ ok: false, reason: "uncountable" });
    expect(refusals(db).map((r) => r.reason)).toEqual(["uncountable"]);
  });

  it("実額が予約を上回ったら見積もりの見直しのため警告を出す", async () => {
    const { budget, warnings } = await setup();
    const { meter } = await openMeter(budget);
    const r = await meter.reserve(plan({ webSearchUses: 0, webFetch: null, reducible: false }));
    if (!r.ok) throw new Error("not reserved");
    await meter.settle(r.ticket, { usage: { ...emptyUsage(), outputTokens: 40_000, requests: 1 }, model: MODEL });
    expect(warnings.join("\n")).toContain("actual cost exceeded the reservation");
    expect(warnings.join("\n")).not.toContain(RAW_ID);
  });

  it("精算できたらしきい値の見回りを呼ぶ (知らせをすぐに出す)", async () => {
    let checks = 0;
    const { budget } = await setup({ onSettled: () => { checks += 1; } });
    const { meter } = await openMeter(budget);
    const r = await meter.reserve(plan({ webSearchUses: 0, webFetch: null }));
    if (!r.ok) throw new Error("not reserved");
    await meter.settle(r.ticket, { usage: { ...emptyUsage(), inputTokens: 10, outputTokens: 10, requests: 1 }, model: MODEL });
    expect(checks).toBe(1);
    const again = await meter.reserve(plan({ webSearchUses: 0, webFetch: null, reducible: false }));
    expect(again.ok).toBe(true);
    await meter.closeOutstanding();
    expect(checks).toBe(2);
  });

  it("精算していない予約はターンの終わりに見積もり額で閉じる", async () => {
    const { db, budget } = await setup();
    const { meter } = await openMeter(budget);
    const r = await meter.reserve(plan({ webSearchUses: 0, webFetch: null }));
    expect(r.ok).toBe(true);
    await meter.closeOutstanding();
    expect(db.prepare("SELECT COUNT(*) AS n FROM org_budget_reservations").get()).toEqual({ n: 0 });
    expect(ledger(db)).toEqual([expect.objectContaining({ estimated: 1 })]);
  });

  it("情報保護の判定で止めた発言も 1 回分として数える (費用は 0、 F5b)", async () => {
    const { db, budget } = await setup();
    const { meter } = await openMeter(budget);
    expect(await meter.countBlockedTurn()).toEqual({ ok: true });
    expect(ledger(db)).toEqual([expect.objectContaining({ micro_usd: 0, turns: 1 })]);
  });

  it("停止スイッチが入れば、 次の予約から断る", async () => {
    const { store, budget } = await setup();
    const { meter } = await openMeter(budget);
    await store.setStopped({ nowMs: NOW, stopped: true, reason: "test" });
    expect(await meter.reserve(plan())).toEqual({ ok: false, reason: "stopped" });
  });
});

describe("ConsultBudget (起動前の判定とターンの口)", () => {
  it("通れば予算の人と会社の印を返す (生の ID ではない)", async () => {
    const { budget } = await setup();
    const admitted = await budget.admitLaunch(launch);
    expect(admitted).toEqual({ ok: true, mark: { person_id: "id-1", company_id: "sub1" } });
  });

  it("停止スイッチ・止めた依頼者・単価の無いモデルは断り、 止めた記録を残す (依頼者の HMAC だけ)", async () => {
    const { db, store, budget } = await setup();
    expect(await budget.admitLaunch({ ...launch, blocked: true })).toEqual({ ok: false, reason: "blocked_requester" });
    expect(await budget.admitLaunch({ ...launch, vendor: "openai", model: "gpt-5.5" })).toEqual({ ok: false, reason: "uncountable" });
    await store.setStopped({ nowMs: NOW, stopped: true, reason: "test" });
    expect(await budget.admitLaunch(launch)).toEqual({ ok: false, reason: "stopped" });
    const rows = refusals(db);
    expect(rows.map((r) => [r.reason, r.stage])).toEqual([["blocked_requester", "launch"], ["uncountable", "launch"], ["stopped", "launch"]]);
    expect(rows[0]!.requester_hmac).toBe("");
    expect(rows[1]!.requester_hmac).toMatch(/^[0-9a-f]{64}$/);
    expect(JSON.stringify(rows)).not.toContain(RAW_ID);
  });

  it("必須の上限が無い会社 (子会社の段が未設定) は組織キーで呼ばない", async () => {
    const { budget } = await setup();
    expect(await budget.admitLaunch({ ...launch, subsidiaryId: "sub-unset" })).toEqual({ ok: false, reason: "required_limit_missing" });
  });

  it("人ごとの同時セッション数 (組織キーのセッションだけ) が上限なら 429 の理由で断る", async () => {
    const { db, budget } = await setup();
    const admitted = await budget.admitLaunch(launch);
    if (!admitted.ok) throw new Error("not admitted");
    const repo = new SessionsRepo(testDbPort(db));
    let n = 0;
    for (let i = 0; i < 2; i += 1) {
      await registerConsultApiSession({ repo, emit: () => {}, newId: () => `cs-${++n}` }, {
        cwd: "/cw", target: { vendor: "anthropic", model: MODEL, effort: "medium" }, scope: "subsidiary", requester: { platform: "discord", id: RAW_ID },
        subsidiaryId: "sub1", departmentId: null, requesterDiscordUserId: RAW_ID, sourceDiscordGuildId: null, sourceDiscordChannelId: null,
        startupTaskText: null, orgBudget: admitted.mark,
      });
    }
    const sessions = new OrgBudgetSessionsRepo(testDbPort(db));
    expect(await sessions.activeForPerson("id-1")).toBe(2);
    expect(await sessions.activeForCompany("sub1")).toBe(2);
    expect(await sessions.activeForPerson("other")).toBe(0);
    expect(await budget.admitLaunch(launch)).toEqual({ ok: false, reason: "person_concurrency" });
    db.prepare("UPDATE sessions SET status = 'ended' WHERE id = 'cs-1'").run();
    expect((await budget.admitLaunch(launch)).ok).toBe(true);
  });

  it("ターンの口は依頼者の HMAC から別の鍵で仮名の ID を作る。 鍵が無ければ送らない", async () => {
    const { budget } = await setup();
    const turn = await openMeter(budget);
    expect(turn.endUserId).toMatch(/^[0-9a-f]{64}$/);
    expect(turn.endUserId).not.toContain(RAW_ID);
    const again = await openMeter(budget);
    expect(again.endUserId).toBe(turn.endUserId);
    const noKey = await setup({ vendorKey: false });
    expect((await openMeter(noKey.budget)).endUserId).toBeNull();
  });

  it("止めた依頼者はターンの口でも断る", async () => {
    const { db, budget } = await setup();
    expect(await budget.openTurn({ ...launch, sessionId: "s1", blocked: true })).toEqual({ ok: false, reason: "blocked_requester" });
    expect(refusals(db)).toEqual([expect.objectContaining({ reason: "blocked_requester", stage: "call" })]);
  });
});
