/**
 * Codex の rate-limit 枠を `codex app-server` の `account/rateLimits/read` で
 * セッション非依存に取得する。
 *
 * 旧経路 (active セッションの rollout token_count 行から拾う) は「生きている
 * codex セッションが 1 つも無いと取れない」構造だったため、 短命の app-server
 * プロセスを起動して直接読む方式に置き換える (2026-07-13 指示)。 呼び出し元
 * (cost-report) は取得失敗時に旧経路へフォールバックするので、 このモジュールは
 * 失敗を null で返す best-effort でよい。
 *
 * 実測レスポンス (codex 0.144.1):
 *   {"rateLimits":{"primary":{"usedPercent":8,"windowDurationMins":10080,
 *     "resetsAt":1784497715},"secondary":null,"planType":"pro",...}}
 * 窓の意味は position (primary/secondary) ではなく windowDurationMins で判定する
 * (アカウントにより 5h 窓が無く weekly が primary に来る)。
 */

import { spawn } from "node:child_process";
import type { CodexRateSharedCache } from "../kvs/codex-rate-shared-cache.js";
import type { CostRate } from "./cost-rate.js";

const DEFAULT_TIMEOUT_MS = 15_000;
/** 10 分毎の cost 更新 × 複数 platform (Discord/Slack/API) で spawn が重複しないよう TTL キャッシュ。 */
const CACHE_TTL_MS = 4 * 60_000;
/** windowDurationMins がこの値以下なら「5H 枠」、超えるなら「週間枠」とみなす。 */
const FIVE_HOUR_MAX_MINS = 12 * 60;
/** 取得失敗時に直近の成功値を返してよい上限 (旧 Claude 使用量取得と同じ方針)。 */
const STALE_FALLBACK_MS = 30 * 60_000;

interface RateWindow {
  usedPercent: number | null;
  resetsAtSec: number | null;
  windowMins: number | null;
}

interface FetchAttempt {
  value: CostRate | null;
  /** Process/service failures may use a recent value; explicit RPC errors must not. */
  allowStale: boolean;
  /** 別のプロセスが取った写し (KVS) を使ったときの、 元の取得の時刻 (ms)。 */
  observedAt?: number;
}

/** 別のプロセスが取りに行っている間に、 写しが置かれるのを待つ長さと間隔。 */
const SHARED_WAIT_MS = 15_000;
const SHARED_POLL_MS = 500;

/**
 * プロセスをまたぐ写し (KVS。 src/kvs/codex-rate-shared-cache.ts)。 KVS を使うプロセスの入口で入れる。
 * 無ければ今までどおりプロセスごとに取る。
 */
let installedShared: CodexRateSharedCache | null = null;

/** プロセスをまたぐ写しを入れる (入口から 1 回。 null で外す)。 */
export function installCodexRateSharedCache(shared: CodexRateSharedCache | null): void {
  installedShared = shared;
}

let cache: { at: number; value: CostRate | null } | null = null;
/** 直近に取得できた値と時刻 (失敗時のフォールバック用)。 */
let lastGood: { at: number; value: CostRate } | null = null;
/** Original observation time; cached fallback must never become fresh again.
 * @implements spec/feature/shared-available-one-shot.md CC-OS-02
 */
export function codexRateObservationTime(value: CostRate | null): number | null {
  return value && lastGood?.value === value ? lastGood.at : null;
}
/**
 * 進行中の取得。 本社 + 子会社 Bot の cost refresh が同じ秒に並ぶと、キャッシュ切れの
 * 瞬間に `codex app-server` が Bot 数ぶん同時に spawn されて本体を数十秒詰まらせる
 * (2026-09-03 実測: 4 並列で各 10 秒)。 1 本に束ねる (single-flight)。
 */
let inFlight: Promise<CostRate | null> | null = null;

/** テスト用: TTL キャッシュを破棄する。 */
export function clearCodexRateLimitsCache(): void {
  cache = null;
  lastGood = null;
  inFlight = null;
}

/**
 * `account/rateLimits/read` のレスポンス (result) を CostRate へ写像する (pure)。
 * 窓は windowDurationMins で 5H / 週間 に振り分ける。 どちらでもない中間長は
 * 近い方 (12h 以下 → 5H) に寄せる。 読めない形なら null。
 */
export function mapRateLimitsToCostRate(result: unknown): CostRate | null {
  if (typeof result !== "object" || result === null) return null;
  const rl = (result as Record<string, unknown>).rateLimits;
  if (typeof rl !== "object" || rl === null) return null;
  const r = rl as Record<string, unknown>;
  const windows = [readWindow(r.primary), readWindow(r.secondary)].filter(
    (w): w is RateWindow => w !== null,
  );
  if (windows.length === 0) return null;
  let fiveHour: RateWindow | null = null;
  let weekly: RateWindow | null = null;
  for (const w of windows) {
    if (w.windowMins !== null && w.windowMins > FIVE_HOUR_MAX_MINS) {
      weekly = weekly ?? w;
    } else {
      fiveHour = fiveHour ?? w;
    }
  }
  // Only an explicit null slot plus well-formed duration evidence proves absence.
  // An omitted/malformed slot might hide another applicable quota window.
  const complete = [r.primary, r.secondary].every(slot => slot === null
    || (readWindow(slot)?.windowMins ?? 0) > 0);
  const absentWindows: NonNullable<CostRate["absentWindows"]> = complete
    ? [...(!fiveHour ? ["fiveHour" as const] : []), ...(!weekly ? ["weekly" as const] : [])] : [];
  return {
    ...(absentWindows.length ? { absentWindows } : {}),
    used5h: fiveHour?.usedPercent ?? null,
    usedWeekly: weekly?.usedPercent ?? null,
    reset5hAt: fiveHour?.resetsAtSec ?? null,
    resetWeeklyAt: weekly?.resetsAtSec ?? null,
    plan: typeof r.planType === "string" && r.planType.trim() ? r.planType.trim() : null,
  };
}

function readWindow(v: unknown): RateWindow | null {
  if (typeof v !== "object" || v === null) return null;
  const w = v as Record<string, unknown>;
  const used = typeof w.usedPercent === "number" && Number.isFinite(w.usedPercent) ? w.usedPercent : null;
  const resets = typeof w.resetsAt === "number" && Number.isFinite(w.resetsAt) && w.resetsAt > 0
    ? Math.floor(w.resetsAt)
    : null;
  const mins = typeof w.windowDurationMins === "number" && Number.isFinite(w.windowDurationMins)
    ? w.windowDurationMins
    : null;
  if (used === null && resets === null) return null;
  return { usedPercent: used, resetsAtSec: resets, windowMins: mins };
}

export interface FetchCodexRateLimitsOptions {
  timeoutMs?: number;
  binary?: string;
  log?: { warn: (m: string) => void; info?: (m: string) => void };
  /** テスト用 spawn 差し替え。 */
  spawnFn?: typeof spawn;
  /** TTL キャッシュを無視して必ず取得する (テスト / 手動更新用)。 */
  force?: boolean;
  /** プロセスをまたぐ写し。 省けば入口で入れたもの、 null なら使わない。 */
  shared?: CodexRateSharedCache | null;
  /** 写しを待つ長さ (テスト用)。 */
  sharedWaitMs?: number;
  /** 待ちの間隔の眠り (テスト用)。 */
  sleep?: (ms: number) => Promise<void>;
}

/**
 * 短命 `codex app-server` を起動して rate-limit 枠を読む。 失敗は null (best-effort)。
 * 結果は {@link CACHE_TTL_MS} キャッシュされ、 cost 描画の多重呼び出しで
 * プロセスを起動し直さない。
 */
export async function fetchCodexRateLimits(
  opts: FetchCodexRateLimitsOptions = {},
): Promise<CostRate | null> {
  if (!opts.force && cache && Date.now() - cache.at < CACHE_TTL_MS) return cache.value;
  if (!opts.force && inFlight) return inFlight;
  const run = fetchShared(opts).catch((e): FetchAttempt => {
    const errorKind = e instanceof Error ? ((e as NodeJS.ErrnoException).code ?? e.name) : "unknown";
    opts.log?.warn(`codex rate-limits fetch failed (${errorKind})`);
    return { value: null, allowStale: true };
  }).then((attempt) => {
    // 別のプロセスの写しなら、 その取得の時刻で数える (古い値を新しく見せない)。
    const finishedAt = attempt.observedAt ?? Date.now();
    let value = attempt.value;
    if (value) {
      lastGood = { at: finishedAt, value };
    } else if (attempt.allowStale && lastGood && finishedAt - lastGood.at < STALE_FALLBACK_MS) {
      // 一時的な失敗 (タイムアウト / spawn 失敗) で cost 面を空にしない。 次の試行は TTL 後。
      opts.log?.warn(
        `codex rate-limits fetch failed; serving last good value from ${Math.round((finishedAt - lastGood.at) / 1000)}s ago`,
      );
      value = lastGood.value;
    }
    cache = { at: finishedAt, value };
    return value;
  }).finally(() => {
    if (inFlight === run) inFlight = null;
  });
  if (!opts.force) inFlight = run;
  return run;
}

/**
 * 写しがあれば使い、 無ければ排他を取って自分で取り、 写しを置く。 ほかのプロセスが取りに行っていれば写しを待ち、
 * 来なければ自分で取る (速さのための排他なので、 2 本走っても正しさは変わらない)。
 */
async function fetchShared(opts: FetchCodexRateLimitsOptions): Promise<FetchAttempt> {
  const shared = opts.shared === undefined ? installedShared : opts.shared;
  if (!shared || opts.force) return fetchOnce(opts);
  const fromShared = (entry: { value: CostRate | null; observedAt: number }): FetchAttempt =>
    ({ value: entry.value, allowStale: entry.value !== null, observedAt: entry.observedAt });
  const hit = await shared.read();
  if (hit) return fromShared(hit);
  const lock = await shared.acquire();
  if (!lock) {
    const sleep = opts.sleep ?? ((ms: number) => new Promise<void>((resolve) => { setTimeout(resolve, ms).unref?.(); }));
    for (let waited = 0; waited < (opts.sharedWaitMs ?? SHARED_WAIT_MS); waited += SHARED_POLL_MS) {
      await sleep(SHARED_POLL_MS);
      const later = await shared.read();
      if (later) return fromShared(later);
    }
    return fetchOnce(opts);
  }
  try {
    const attempt = await fetchOnce(opts);
    // 一時的な失敗 (allowStale) は写さない (ほかのプロセスの直近の値を空で上書きしない)。
    if (attempt.value !== null || !attempt.allowStale) await shared.write({ value: attempt.value, observedAt: Date.now() });
    return attempt;
  } finally {
    await lock.release();
  }
}

function fetchOnce(opts: FetchCodexRateLimitsOptions): Promise<FetchAttempt> {
  const timeoutMs = opts.timeoutMs ?? DEFAULT_TIMEOUT_MS;
  const binary = opts.binary ?? "codex";
  const spawnFn = opts.spawnFn ?? spawn;
  // Windows では .cmd shim を解決するため cmd.exe 経由で起動する (POSIX は直接)。
  const isWindows = process.platform === "win32";
  const args = ["app-server", "--listen", "stdio://"];
  const child = isWindows
    ? spawnFn(process.env.ComSpec ?? "cmd.exe", ["/d", "/s", "/c", binary, ...args], { stdio: ["pipe", "pipe", "ignore"] })
    : spawnFn(binary, args, { stdio: ["pipe", "pipe", "ignore"] });

  return new Promise<FetchAttempt>((resolve) => {
    let buf = "";
    let done = false;
    const finish = (value: CostRate | null, allowStale = true): void => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      try { child.kill(); } catch { /* already dead; best-effort */ }
      resolve({ value, allowStale });
    };
    const timer = setTimeout(() => {
      opts.log?.warn(`codex rate-limits fetch timed out after ${timeoutMs}ms`);
      finish(null);
    }, timeoutMs);
    timer.unref?.();

    child.on("error", (e) => {
      opts.log?.warn(`codex app-server spawn failed (${(e as NodeJS.ErrnoException).code ?? e.name})`);
      finish(null);
    });
    child.on("exit", () => finish(null));

    child.stdout?.on("data", (d: Buffer) => {
      buf += d.toString("utf8");
      let i: number;
      while ((i = buf.indexOf("\n")) >= 0) {
        const line = buf.slice(0, i);
        buf = buf.slice(i + 1);
        let msg: unknown;
        try { msg = JSON.parse(line); } catch { continue; }
        if (typeof msg !== "object" || msg === null) continue;
        const m = msg as Record<string, unknown>;
        if (m.id === 1) {
          // initialize 完了 → initialized 通知 + 本命リクエスト。
          write({ jsonrpc: "2.0", method: "initialized", params: {} });
          write({ jsonrpc: "2.0", id: 2, method: "account/rateLimits/read", params: {} });
        } else if (m.id === 2) {
          if ("result" in m) {
            const value = mapRateLimitsToCostRate(m.result);
            finish(value, value !== null);
          } else {
            // The server error payload can contain account or local-environment details.
            opts.log?.warn("codex rate-limits read returned an error response");
            finish(null, false);
          }
        }
      }
    });

    const write = (o: unknown): void => {
      try { child.stdin?.write(JSON.stringify(o) + "\n"); } catch { finish(null); }
    };
    write({
      jsonrpc: "2.0",
      id: 1,
      method: "initialize",
      params: { clientInfo: { name: "concordia-cost", title: "Concordia cost", version: "0.1.0" } },
    });
  });
}
