/**
 * Codex の枠 (`codex app-server` の rateLimits) のプロセスをまたぐキャッシュ (spec/feature/kvs-signals.md の
 * SPEC-CC-KVS-CACHE)。
 *
 * Codex の枠は本体・cost-worker・workflow-worker・chat-worker がそれぞれ 4 分ごとに `codex app-server` を起こして
 * 読んでいた。 KVS を使うときは:
 * - 読んだ値 (数・リセットの時刻・plan の語・取得の時刻だけ) を `cache:codex-rate` (hash、 TTL 4 分) に置き、 ほかの
 *   プロセスはそれを使う。 本文・アカウントの ID は置かない (cost-rate.ts の CostRate の数と語だけ)。
 * - 取りに行くプロセスを速さのための排他 (`lock:codex-rate-limits`、 20 秒) で 1 本にする。 ほかのプロセスが取りに
 *   行っている間は、 写しが置かれるのを短く待ち、 来なければ自分で取りに行く。
 * - KVS が無い・落ちている: 今までどおりプロセスごとに取る (codex-rate-limits.ts の 4 分のキャッシュと single-flight)。
 *
 * SRP: CostRate と KVS の hash の写しと、 排他の取り外しだけ。 取得の流れは codex-rate-limits.ts。
 */
import type { CostRate } from "../cost/cost-rate.js";
import type { ConcordiaKvs } from "./concordia-kvs.js";
import { CODEX_RATE_FIELDS } from "./kvs-schema.js";
import { acquireSpeedLock } from "./speed-lock.js";

/** 写しの TTL (codex-rate-limits.ts の CACHE_TTL_MS と同じ)。 */
export const CODEX_RATE_SHARED_TTL_MS = 4 * 60_000;
/** 取りに行く排他の長さ (`codex app-server` の打ち切り 15 秒より長く)。 */
export const CODEX_RATE_LOCK_TTL_MS = 20_000;

export interface SharedCodexRate {
  readonly value: CostRate | null;
  /** 取得した時刻 (ms)。 */
  readonly observedAt: number;
}

/** codex-rate-limits.ts が使う口。 */
export interface CodexRateSharedCache {
  read(): Promise<SharedCodexRate | null>;
  write(entry: SharedCodexRate): Promise<void>;
  /** 取りに行く排他を取る。 ほかのプロセスが取りに行っていれば null。 */
  acquire(): Promise<{ release(): Promise<void> } | null>;
}

type Fields = Record<string, string | number>;

const check = (name: keyof typeof CODEX_RATE_FIELDS, value: unknown): boolean => CODEX_RATE_FIELDS[name](value);

/** CostRate を KVS の hash の項目にする。 許可リストの形にできなければ null (写さない)。 */
export function codexRateToFields(entry: SharedCodexRate): Fields | null {
  if (!check("observedAt", entry.observedAt)) return null;
  const fields: Fields = { observedAt: entry.observedAt };
  const value = entry.value;
  if (value === null) return { ...fields, empty: "1" };
  const numbers: Array<[keyof typeof CODEX_RATE_FIELDS, number | null]> = [
    ["used5h", value.used5h], ["usedWeekly", value.usedWeekly], ["reset5hAt", value.reset5hAt], ["resetWeeklyAt", value.resetWeeklyAt],
  ];
  for (const [name, number] of numbers) {
    if (number === null) continue;
    if (!check(name, number)) return null;
    fields[name] = number;
  }
  if (value.plan !== null) {
    const plan = value.plan.toLowerCase();
    if (!check("plan", plan)) return null;
    fields.plan = plan;
  }
  if (value.absentWindows?.length) {
    const absent = [...value.absentWindows].sort().join(",");
    if (!check("absentWindows", absent)) return null;
    fields.absentWindows = absent;
  }
  return fields;
}

/** KVS の hash の項目から CostRate に戻す。 形が合わなければ null。 */
export function fieldsToCodexRate(fields: Fields | null): SharedCodexRate | null {
  if (!fields || typeof fields.observedAt !== "number") return null;
  const observedAt = fields.observedAt;
  if (fields.empty === "1") return { value: null, observedAt };
  const num = (name: string): number | null => (typeof fields[name] === "number" ? (fields[name] as number) : null);
  const absent = typeof fields.absentWindows === "string" ? (fields.absentWindows.split(",") as Array<"fiveHour" | "weekly">) : [];
  return {
    observedAt,
    value: {
      ...(absent.length ? { absentWindows: absent } : {}),
      used5h: num("used5h"),
      usedWeekly: num("usedWeekly"),
      reset5hAt: num("reset5hAt"),
      resetWeeklyAt: num("resetWeeklyAt"),
      plan: typeof fields.plan === "string" ? fields.plan : null,
    },
  };
}

/** KVS の上の写し。 KVS を使わないときは null を返す (呼ぶ側は今までどおり)。 */
export function createCodexRateSharedCache(kvs: ConcordiaKvs, nowMs: () => number = Date.now): CodexRateSharedCache | null {
  if (!kvs.enabled) return null;
  return {
    async read() {
      const fields = await kvs.call("codex-rate:read", (port) => port.readHash("codexRateCache", null), null);
      const entry = fieldsToCodexRate(fields);
      if (!entry || nowMs() - entry.observedAt >= CODEX_RATE_SHARED_TTL_MS) return null;
      return entry;
    },
    async write(entry) {
      const fields = codexRateToFields(entry);
      if (!fields) return;
      await kvs.call("codex-rate:write", (port) => port.writeHash("codexRateCache", null, fields, { ttlMs: CODEX_RATE_SHARED_TTL_MS }), true);
    },
    async acquire() {
      return acquireSpeedLock(kvs, "codex-rate-limits", CODEX_RATE_LOCK_TTL_MS);
    },
  };
}
