// Cc 自身の AI の予算 (計画の決定 71) の期待値を TS 版の組織キー予算で書き出す。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/ai-budget.mjs > native/parity/fixtures/ai-budget.json
// 動かすのは TS 版そのもの: src/cost/price-table.ts・src/org-budget/{budget-*,port-org-budget-store,port-org-budget-admin}.ts・src/api/org-budgets.ts。
// 予約は「Cc 自身」の主体だけを使う (C++ 版が写したのはこの 2 段だけ)。会社の段の設定は置かない。
import crypto from "node:crypto";
import { register, syncBuiltinESMExports } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
let now = Date.parse("2026-12-31T14:30:00.000Z"); // 日本時間の 23:30。日と月の境をまたぐ
Date.now = () => now;
let sequence = 0;
crypto.randomUUID = () => `00000000-0000-4000-8000-${String(++sequence).padStart(12, "0")}`;
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { orgKeyPrice, priceTableVersion } = await load("cost/price-table.ts");
const { estimateCallMaxCost, textTokensUpperBound } = await load("org-budget/budget-estimate.ts");
const { actualCallCostMicroUsd } = await load("org-budget/budget-settlement.ts");
const { budgetPeriodKeys } = await load("org-budget/budget-period.ts");
const { reachedThresholds } = await load("org-budget/budget-thresholds.ts");
const { PortOrgBudgetStore } = await load("org-budget/port-org-budget-store.ts");
const { PortOrgBudgetAdmin } = await load("org-budget/port-org-budget-admin.ts");
const { orgBudgetsRouter } = await load("api/org-budgets.ts");

const models = ["claude-opus-5-5", "claude-opus-5-6", "claude-opus-5", "claude-opus-4-8", "claude-opus-4-1", "claude-opus-4", "claude-opus-4x", "Claude-Sonnet-5-5", "claude-sonnet-4-6", "claude-3-5-sonnet",
  "claude-haiku-5-5", "claude-haiku-4-5", "claude-3-5-haiku", "claude-3-haiku", "claude-fable-5-2", "claude-mythos-preview", "opus", "gpt-6.2-sol", ""];
const prices = models.map((model) => ({ model, price: orgKeyPrice("anthropic", model) }));
const texts = ["", "a", "abcd", "abcde", "日本語", "mix 日本 語!", "😀 emoji", "line\nbreak\t"].map((text) => ({ text, tokens: textTokensUpperBound(text) }));
const estimates = [];
for (const model of ["claude-sonnet-5-5", "claude-haiku-5-5", "unknown"]) {
  for (const [inputTokens, maxOutputTokens, webSearchUses, fetchUses, countsTurn] of [[0, 0, 0, 0, true], [1234, 16000, 0, 0, true], [1234, 16000, 3, 0, false], [999, 4000, 2, 5, true]]) {
    estimates.push({ model, inputTokens, maxOutputTokens, webSearchUses, fetchUses, maxContentTokens: 20000, countsTurn, result: estimateCallMaxCost({
      price: orgKeyPrice("anthropic", model), inputTokens, maxOutputTokens, webSearchUses, webFetch: fetchUses ? { uses: fetchUses, maxContentTokens: 20000 } : null, countsTurn }) });
  }
}
const usage = (inputTokens, outputTokens, more = {}) => ({ inputTokens, outputTokens, cacheReadTokens: 0, cacheWrite5mTokens: 0, cacheWrite1hTokens: 0, webSearchRequests: 0, webFetchRequests: 0, ...more });
const costs = [];
for (const model of ["claude-sonnet-5-5", "claude-haiku-5-5", "unknown"]) {
  for (const value of [usage(0, 0), usage(1001, 333), usage(7, 3, { cacheReadTokens: 11, cacheWrite5mTokens: 13, cacheWrite1hTokens: 17 }), usage(1, 1, { webSearchRequests: 3, webFetchRequests: 2 })]) {
    costs.push({ model, usage: value, microUsd: actualCallCostMicroUsd(orgKeyPrice("anthropic", model), value) });
  }
}
const periods = [Date.UTC(2026, 11, 31, 14, 59, 59, 999), Date.UTC(2026, 11, 31, 15), Date.UTC(2027, 1, 28, 15), 0].map((at) => ({ at, keys: budgetPeriodKeys(at) }));
const thresholds = [[null, 5], [0, 5], [100, 79], [100, 80], [100, 100], [100, 250]].map(([limitMicroUsd, afterMicroUsd]) => ({ limitMicroUsd, afterMicroUsd,
  reached: reachedThresholds({ limitMicroUsd, afterMicroUsd, thresholds: [0.8, 1], alreadyNotified: [] }) }));

const { db, raw } = await openTsDb(load);
const store = new PortOrgBudgetStore({ db, keyring: null });
const admin = new PortOrgBudgetAdmin({ db, keyring: () => null, subsidiaries: async () => [] });
const router = orgBudgetsRouter({ admin, authorize: async (_c, next) => next(), nowMs: () => now });

const steps = [];
const http = async (method, target, body) => {
  now += 1000;
  const result = await callRoute(router, method, target, body);
  steps.push({ kind: "http", at: now, method, target: `/v1/admin/budgets${target}`, ...(body === undefined ? {} : { body }), status: result.status, response: JSON.parse(result.body) });
};
const reserve = async (microUsd, { model = "claude-sonnet-5-5", vendor = "anthropic", ttlMs = 60_000 } = {}) => {
  now += 1000;
  const estimate = microUsd === null ? null : { microUsd, turns: 1 };
  const result = await store.reserve({ nowMs: now, launchKind: "self", vendor, model, subject: { kind: "self" }, sessionId: null, estimate, requester: null, ttlMs });
  steps.push({ kind: "reserve", at: now, vendor, model, estimate, ttlMs, result });
  return result.ok ? result.reservationId : null;
};
const settle = async (id, model, value) => {
  now += 1000;
  const result = await store.settle({ reservationId: id, nowMs: now, model, usage: value });
  steps.push({ kind: "settle", at: now, id, model, usage: value, result });
};
const expire = async () => {
  now += 1000;
  steps.push({ kind: "expire", at: now, result: await store.expireReservations(now) });
};
const show = async () => {
  for (const target of ["/org", "/org/anthropic", "/self", "/ledger", "/refusals"]) await http("GET", target);
};
const limit = (usd, turns = null) => ({ usd, turns });

await show();
await reserve(1000); // 上限が無い
for (const body of [undefined, {}, { day: limit(1), month: limit(null), reserve_usd: 0 }, { day: limit(-1), month: limit(1, 1.5), reserve_usd: "1", more: 1 }, { day: limit(1), month: limit(2), reserve_usd: 3, reason: "r".repeat(501) },
  { day: limit(1), month: limit(2), reserve_usd: 3 }]) await http("PUT", "/org/anthropic", body);
await http("PUT", "/org/other", { day: limit(1), month: limit(2), reserve_usd: 0 });
await http("GET", "/org/other");
await http("PUT", "/org/anthropic", { day: limit(0.5, 5), month: limit(1.234567, null), reserve_usd: 0.1, reason: "はじめの上限" });
const first = await reserve(300_000);
await reserve(null);
await reserve(1000, { vendor: "openai" });
await reserve(250_000); // 組織の日を超える
await settle(first, "claude-sonnet-5-5", usage(1001, 333, { cacheReadTokens: 10, cacheWrite5mTokens: 3, cacheWrite1hTokens: 4, webSearchRequests: 1, webFetchRequests: 2 }));
await settle(first, "claude-sonnet-5-5", usage(1, 1));
await http("PUT", "/self", { day: limit(0.2), month: limit(null, 3) });
await http("PUT", "/self", { day: limit(null), month: limit(2_000_000) });
const second = await reserve(150_000);
await reserve(60_000); // 自分の日を超える
await settle(second, "unknown-model", usage(10, 10)); // 単価が無い → 見積もり額
const third = await reserve(1000, { ttlMs: 5000 });
await settle("nope", "claude-sonnet-5-5", null);
await show();
now += 10_000;
await expire();
await expire();
await settle(third, "claude-sonnet-5-5", usage(1, 1));
await reserve(1000); // 回数の上限 (月 3 回)
await http("PUT", "/stop", { stopped: "yes" });
await http("PUT", "/stop", { stopped: true, reason: "止める" });
await reserve(1);
await reserve(1);
await http("GET", "/stop");
await http("PUT", "/stop", { stopped: false });
now += 3_600_000; // 日本時間の翌日 (翌月)
await reserve(1000);
await show();
for (const query of ["?limit=2", "?limit=2&offset=1", "?limit=0&offset=-1", "?limit=1.5&offset=x", "?limit=999", `?since=${now - 1_000_000}`, "?since=abc", "?company_id=hq", "?company_id=other"]) await http("GET", `/ledger${query}`);
await http("GET", "/refusals?limit=1&offset=1");
await http("GET", "/log");
await http("GET", "/log?limit=2&offset=2");

const tables = {};
for (const name of ["limits", "reservations", "ledger", "usage", "refusals", "notices", "admin_log", "switches"]) tables[`org_budget_${name}`] = tableColumns(raw, `org_budget_${name}`);
process.stdout.write(`${JSON.stringify({ priceVersion: priceTableVersion(), prices, texts, estimates, costs, periods, thresholds, steps, tables }, null, 1)}\n`);
