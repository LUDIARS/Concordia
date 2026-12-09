/**
 * コスト / 使用量の「データ収集」を platform 非依存で集約する。 limit sampler (ローカルの
 * cost_limit_samples への保存) が使う。
 *
 * 2026-12-06 (neco 決定): 残量・費用は Discord/Slack に投稿せず、 Concordia の WebUI で見る。
 * 以前ここにあった Discord の cost チャンネル / Slack の cost Canvas 向けの markdown 描画は撤去した。
 */

import type { SessionsRepo } from "../db/sessions-repo.js";
import type { SessionRow } from "../shared/types.js";
import { fetchClaudeUsage, type ClaudeUsage } from "./claude-usage.js";
import { fetchCodexRateLimits } from "./codex-rate-limits.js";
import type { AgyUsage } from "./agy-usage.js";
import { fetchAgyUsage } from "./agy-usage-fetch.js";
import { readGrokUsage, type GrokUsage } from "./grok-usage.js";
import { mapRolloutRateLimitsToCostRate } from "./codex-rollout-rate.js";
import type { Totals } from "../cost/log-usage.js";
import { cachedReadSessionUsage, readLatestCodexTokenCountLine } from "./session-usage-cache.js";

/** 使用量取得時の任意ロガー (fetchCodexRateLimits / fetchClaudeUsage の log と同形)。 */
type UsageLogger = { warn: (msg: string) => void; info?: (msg: string) => void };
type PerfLogger = { warn: (msg: string) => void; info?: (msg: string) => void };

// CostRate は取得側 (codex-rate-limits) と共有するため cost-rate.ts へ分離。
// 既存 import 互換のためここから再エクスポートする。
export type { CostRate } from "./cost-rate.js";
import type { CostRate } from "./cost-rate.js";

/** cost 本文を描くのに必要な集計済みデータ一式。 */
export interface CostReport {
  codexTotals: Totals;
  claudeTotals: Totals;
  geminiTotals: Totals;
  codexRate: CostRate;
  /** Claude の利用枠。 資格情報ファイルは読まないので、 別アカウントの取得経路ができるまで null。 */
  claudeUsage: ClaudeUsage | null;
  /** Gemini (Antigravity CLI `/usage`) の 5H / 週間枠。取得できなければ null、旧データは未設定。 */
  geminiUsage?: AgyUsage | null;
  grokUsage?: GrokUsage | null;
}

/**
 * active セッションのログから Codex/Claude のトークン累計と rate-limit を集計し、
 * Claude の利用枠は資格情報を読まずに取れる経路だけを使う (現状は取得しない = null)。 描画前のデータ収集を 1 箇所に集約。
 */
export async function collectCostReport(
  sessionsRepo: SessionsRepo,
  opts?: {
    usageLog?: UsageLogger;
    perfLog?: PerfLogger;
    allowFullScan?: boolean;
    /** テスト用: codex rate-limit fetcher の差し替え (既定 fetchCodexRateLimits)。 */
    codexRateFetcher?: () => Promise<CostRate | null>;
    /** テスト用: Gemini (agy /usage) の利用枠 fetcher の差し替え (既定 fetchAgyUsage)。 */
    agyUsageFetcher?: () => Promise<AgyUsage | null>;
    grokUsageReader?: () => Promise<GrokUsage | null>;
  },
): Promise<CostReport> {
  const totalStartedAt = Date.now();
  const logStep = (name: string, startedAt: number, extra = ""): void => {
    const duration = Date.now() - startedAt;
    const msg = `cost-report ${name} duration_ms=${duration}${extra}`;
    if (duration >= 1000) opts?.perfLog?.warn(msg);
    else opts?.perfLog?.info?.(msg);
  };
  let startedAt = Date.now();
  const active = await sessionsRepo.listSessions({ status: "active" });
  logStep("list-active-sessions", startedAt, ` sessions=${active.length}`);
  await yieldToEventLoop();
  startedAt = Date.now();
  const codex = active.filter((s) => s.provider === "codex-cli");
  const claude = active.filter((s) => s.provider === "claude-code");
  const gemini = active.filter((s) => s.provider === "antigravity-cli");
  logStep("split-sessions", startedAt, ` codex=${codex.length} claude=${claude.length}`);
  await yieldToEventLoop();
  startedAt = Date.now();
  const allowFullScan = opts?.allowFullScan !== false;
  const codexTotals = await aggregate(codex, allowFullScan);
  logStep("aggregate-codex", startedAt, ` sessions=${codex.length}`);
  await yieldToEventLoop();
  startedAt = Date.now();
  const claudeTotals = await aggregate(claude, allowFullScan);
  logStep("aggregate-claude", startedAt, ` sessions=${claude.length}`);
  await yieldToEventLoop();
  // Gemini snapshots are bounded even in worker mode, where JSONL full scans are disabled.
  const geminiTotals = await aggregate(gemini, true);
  await yieldToEventLoop();
  startedAt = Date.now();
  // rate 枠は `codex app-server` の account/rateLimits/read でセッション非依存に取る
  // (2026-07-13〜)。 取得失敗時のみ旧経路 (active セッションの rollout token_count 行)
  // へフォールバックする。
  const fetchRate = opts?.codexRateFetcher ?? (() => fetchCodexRateLimits({ log: opts?.usageLog }));
  const apiRate = await fetchRate();
  const codexRate = apiRate ?? (await aggregateCodexRate(codex, allowFullScan));
  logStep("codex-rate", startedAt, ` source=${apiRate ? "app-server" : `sessions(${codex.length})`}`);
  await yieldToEventLoop();
  startedAt = Date.now();
  // Claude Code の資格情報ファイルを読んで内部用の使用量 API を叩く経路は撤去した (2026-12-06 C1)。
  // 別アカウントの使用量は将来 API 応答から取る。 それまで fetchClaudeUsage は null を返す。
  const claudeUsage = await fetchClaudeUsage(opts?.usageLog ? { log: opts.usageLog } : {});
  logStep("fetch-claude-usage", startedAt, ` available=${claudeUsage ? 1 : 0}`);
  await yieldToEventLoop();
  startedAt = Date.now();
  // Gemini (Antigravity) の 5H / 週間枠は `agy -p /usage` で取る (2026-11-21)。失敗は null。
  const geminiUsage = await (opts?.agyUsageFetcher ?? (() => fetchAgyUsage({ log: opts?.usageLog })))()
    .catch(() => null);
  logStep("fetch-agy-usage", startedAt, ` available=${geminiUsage ? 1 : 0}`);
  const grokUsage = await (opts?.grokUsageReader ?? readGrokUsage)();
  opts?.perfLog?.info?.(`cost-report total duration_ms=${Date.now() - totalStartedAt}`);
  return { codexTotals, claudeTotals, geminiTotals, codexRate, claudeUsage, geminiUsage, grokUsage };
}

async function aggregate(sessions: SessionRow[], allowFullScan: boolean): Promise<Totals> {
  const out: Totals = { input: 0, cached: 0, output: 0, total: 0 };
  if (!allowFullScan) return out;
  for (const s of sessions) {
    const t = await cachedReadSessionUsage(s, { allowFullScan });
    if (!t) continue;
    out.input += t.input;
    out.cached += t.cached;
    out.output += t.output;
    out.total += t.total;
  }
  return out;
}

async function aggregateCodexRate(sessions: SessionRow[], allowFullScan: boolean): Promise<CostRate> {
  let minRemain5h: number | null = null;
  let minRemainWeekly: number | null = null;
  let minReset5h: number | null = null;
  let minResetWeekly: number | null = null;
  if (!allowFullScan) {
    return {
      used5h: null,
      usedWeekly: null,
      reset5hAt: null,
      resetWeeklyAt: null,
      plan: null,
    };
  }
  // rate と plan は同じ token_count 行から取れるので、 セッションあたり 1 回だけ読む
  // (旧実装は plan のためだけに readCodexRate をもう一周していた)。
  const rates = await Promise.all(sessions.map((s) => readCodexRate(s, allowFullScan)));
  for (const r of rates) {
    if (!r) continue;
    const r5 = remain(r.used5h);
    const rw = remain(r.usedWeekly);
    if (r5 !== null) minRemain5h = minRemain5h === null ? r5 : Math.min(minRemain5h, r5);
    if (rw !== null) minRemainWeekly = minRemainWeekly === null ? rw : Math.min(minRemainWeekly, rw);
    if (r.reset5hAt !== null) minReset5h = minReset5h === null ? r.reset5hAt : Math.min(minReset5h, r.reset5hAt);
    if (r.resetWeeklyAt !== null) minResetWeekly = minResetWeekly === null ? r.resetWeeklyAt : Math.min(minResetWeekly, r.resetWeeklyAt);
  }
  return {
    used5h: minRemain5h === null ? null : 100 - minRemain5h,
    usedWeekly: minRemainWeekly === null ? null : 100 - minRemainWeekly,
    reset5hAt: minReset5h,
    resetWeeklyAt: minResetWeekly,
    plan: firstString(...rates.map((r) => r?.plan ?? null)),
  };
}

async function readCodexRate(s: SessionRow, allowFullScan: boolean): Promise<CostRate | null> {
  const o = await readLatestCodexTokenCountLine(s, { allowFullScan });
  if (!o) return null;
  return mapRolloutRateLimitsToCostRate(o.payload);
}

function firstString(...values: unknown[]): string | null {
  for (const v of values) {
    if (typeof v === "string" && v.trim()) return v.trim();
  }
  return null;
}

export function remain(used: number | null): number | null {
  if (used === null) return null;
  return Math.max(0, Math.min(100, 100 - used));
}


function yieldToEventLoop(): Promise<void> {
  return new Promise((resolve) => setImmediate(resolve));
}
