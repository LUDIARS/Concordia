import { EventEmitter } from "node:events";
import type { ChildProcess, spawn } from "node:child_process";
import { beforeEach, describe, expect, it } from "vitest";
import { FakeKvs, fakeConcordiaKvs } from "../../tests/helpers/fake-kvs.js";
import { clearCodexRateLimitsCache, codexRateObservationTime, fetchCodexRateLimits } from "../cost/codex-rate-limits.js";
import type { CostRate } from "../cost/cost-rate.js";
import { NO_KVS } from "./concordia-kvs.js";
import {
  CODEX_RATE_SHARED_TTL_MS,
  codexRateToFields,
  createCodexRateSharedCache,
  fieldsToCodexRate,
  type CodexRateSharedCache,
} from "./codex-rate-shared-cache.js";
import { acquireSpeedLock } from "./speed-lock.js";

const RATE: CostRate = { absentWindows: ["fiveHour"], used5h: null, usedWeekly: 12, reset5hAt: null, resetWeeklyAt: 1784497715, plan: "Pro" };
const OK = { rateLimits: { primary: { usedPercent: 12, windowDurationMins: 10080, resetsAt: 1784497715 }, planType: "pro" } };

/** app-server の初期化応答と rateLimits の応答を返す偽の spawn。 */
function fakeSpawn(result: unknown | Error): { spawnFn: typeof spawn; calls: () => number } {
  let calls = 0;
  const spawnFn = ((): ChildProcess => {
    calls += 1;
    const child = new EventEmitter() as ChildProcess & { stdout: EventEmitter; stdin: { write: (s: string) => void } };
    const stdout = new EventEmitter();
    child.stdout = stdout as never;
    child.kill = (() => true) as ChildProcess["kill"];
    child.stdin = {
      write: (line: string) => {
        const msg = JSON.parse(line) as { id?: number };
        if (msg.id === 1) setImmediate(() => stdout.emit("data", Buffer.from(JSON.stringify({ id: 1, result: {} }) + "\n")));
        if (msg.id === 2) {
          setImmediate(() => {
            if (result instanceof Error) child.emit("error", result);
            else stdout.emit("data", Buffer.from(JSON.stringify({ id: 2, result }) + "\n"));
          });
        }
      },
    } as never;
    return child;
  }) as unknown as typeof spawn;
  return { spawnFn, calls: () => calls };
}

describe("速さのための排他 (SPEC-CC-KVS-SPEED-LOCK)", () => {
  it("1 つのプロセスだけが取れ、 外すと次が取れる。 外すのは自分の印だけ", async () => {
    const fake = new FakeKvs();
    const a = await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000);
    expect(a?.held).toBe(true);
    expect(await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000)).toBeNull();
    await a!.release();
    const b = await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000);
    expect(b?.held).toBe(true);
    await a!.release();
    expect(await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000)).toBeNull();
  });

  it("外し忘れても TTL で消える", async () => {
    const fake = new FakeKvs();
    await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000);
    fake.advance(20_000);
    expect((await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000))?.held).toBe(true);
  });

  it("KVS が無い・落ちているときは取れたものとして自分で処理する (held=false)", async () => {
    expect((await acquireSpeedLock(NO_KVS, "codex-rate-limits", 20_000))?.held).toBe(false);
    const fake = new FakeKvs();
    fake.down = true;
    expect((await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000))?.held).toBe(false);
  });
});

describe("Codex の枠の写し (SPEC-CC-KVS-CACHE)", () => {
  beforeEach(() => clearCodexRateLimitsCache());

  it("数と語だけを写し、 戻すと同じ値になる (plan は小文字)", () => {
    const fields = codexRateToFields({ value: RATE, observedAt: 5_000 });
    expect(fields).toEqual({ observedAt: 5_000, usedWeekly: 12, resetWeeklyAt: 1784497715, plan: "pro", absentWindows: "fiveHour" });
    expect(fieldsToCodexRate(fields)).toEqual({ observedAt: 5_000, value: { ...RATE, plan: "pro" } });
    expect(fieldsToCodexRate(codexRateToFields({ value: null, observedAt: 7 }))).toEqual({ value: null, observedAt: 7 });
  });

  it("許可リストの形にできない値は写さない", () => {
    expect(codexRateToFields({ value: { ...RATE, plan: "plan with spaces" }, observedAt: 5 })).toBeNull();
    expect(codexRateToFields({ value: { ...RATE, usedWeekly: Number.NaN }, observedAt: 5 })).toBeNull();
    expect(codexRateToFields({ value: RATE, observedAt: 0 })).toBeNull();
  });

  it("KVS を使わないときは写しを作らない", () => {
    expect(createCodexRateSharedCache(NO_KVS)).toBeNull();
  });

  it("写しは 4 分を過ぎたら読まない", async () => {
    const fake = new FakeKvs();
    let now = 1_000_000;
    const shared = createCodexRateSharedCache(fakeConcordiaKvs(fake), () => now)!;
    await shared.write({ value: RATE, observedAt: now });
    expect((await shared.read())?.value?.usedWeekly).toBe(12);
    now += CODEX_RATE_SHARED_TTL_MS;
    expect(await shared.read()).toBeNull();
  });

  it("ほかのプロセスの写しがあれば app-server を起こさず、 その取得の時刻で数える", async () => {
    const fake = new FakeKvs();
    const observedAt = Date.now() - 30_000;
    await createCodexRateSharedCache(fakeConcordiaKvs(fake))!.write({ value: RATE, observedAt });
    const spawnCount = fakeSpawn(OK);
    const value = await fetchCodexRateLimits({ spawnFn: spawnCount.spawnFn, shared: createCodexRateSharedCache(fakeConcordiaKvs(fake)) });
    expect(spawnCount.calls()).toBe(0);
    expect(value?.usedWeekly).toBe(12);
    expect(codexRateObservationTime(value)).toBe(observedAt);
  });

  it("写しが無ければ排他を取って 1 回だけ取りに行き、 写しを置いて排他を外す", async () => {
    const fake = new FakeKvs();
    const spawnCount = fakeSpawn(OK);
    const value = await fetchCodexRateLimits({ spawnFn: spawnCount.spawnFn, shared: createCodexRateSharedCache(fakeConcordiaKvs(fake)) });
    expect(spawnCount.calls()).toBe(1);
    expect(value?.usedWeekly).toBe(12);
    expect(fake.entries.has("concordia:cache:codex-rate")).toBe(true);
    expect(fake.entries.has("concordia:lock:codex-rate-limits")).toBe(false);
    expect(fake.keysWithoutTtl()).toEqual([]);
  });

  it("ほかのプロセスが取りに行っている間は写しを待ち、 来たらそれを使う", async () => {
    const fake = new FakeKvs();
    const other = await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000);
    const otherCache = createCodexRateSharedCache(fakeConcordiaKvs(fake))!;
    let sleeps = 0;
    const spawnCount = fakeSpawn(OK);
    const value = await fetchCodexRateLimits({
      spawnFn: spawnCount.spawnFn,
      shared: createCodexRateSharedCache(fakeConcordiaKvs(fake)),
      sleep: async () => {
        sleeps += 1;
        if (sleeps === 2) await otherCache.write({ value: { ...RATE, usedWeekly: 30 }, observedAt: Date.now() });
      },
    });
    expect(spawnCount.calls()).toBe(0);
    expect(value?.usedWeekly).toBe(30);
    await other!.release();
  });

  it("待っても写しが来なければ自分で取りに行く", async () => {
    const fake = new FakeKvs();
    await acquireSpeedLock(fakeConcordiaKvs(fake), "codex-rate-limits", 20_000);
    const spawnCount = fakeSpawn(OK);
    const value = await fetchCodexRateLimits({
      spawnFn: spawnCount.spawnFn,
      shared: createCodexRateSharedCache(fakeConcordiaKvs(fake)),
      sharedWaitMs: 1_000,
      sleep: async () => undefined,
    });
    expect(spawnCount.calls()).toBe(1);
    expect(value?.usedWeekly).toBe(12);
  });

  it("一時的な失敗は写さない (ほかのプロセスの値を空で上書きしない)", async () => {
    const fake = new FakeKvs();
    const writes: unknown[] = [];
    const base = createCodexRateSharedCache(fakeConcordiaKvs(fake))!;
    const shared: CodexRateSharedCache = { ...base, write: async (entry) => { writes.push(entry); } };
    const value = await fetchCodexRateLimits({ spawnFn: fakeSpawn(new Error("spawn failed")).spawnFn, shared });
    expect(value).toBeNull();
    expect(writes).toEqual([]);
    expect(fake.entries.has("concordia:lock:codex-rate-limits")).toBe(false);
  });

  it("KVS が落ちていれば今までどおりプロセスの中で取る", async () => {
    const fake = new FakeKvs();
    const shared = createCodexRateSharedCache(fakeConcordiaKvs(fake));
    fake.down = true;
    const spawnCount = fakeSpawn(OK);
    const value = await fetchCodexRateLimits({ spawnFn: spawnCount.spawnFn, shared });
    expect(spawnCount.calls()).toBe(1);
    expect(value?.usedWeekly).toBe(12);
  });
});
