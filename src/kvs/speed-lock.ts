/**
 * 速さのための排他 (spec/feature/kvs-signals.md の SPEC-CC-KVS-SPEED-LOCK)。
 *
 * 重い処理 (外のプロセスの起動など) を、 プロセスをまたいで 1 本に束ねるための印 (`SET lock:<名前> <印> NX PX <ms>`)。
 * 排他は速さのためだけで、 正しさには使わない: KVS が消えても・落ちていても、 同じ処理が 2 本走るだけで済むものに限る。
 * 正しさに関わる lease (worker の lease・予算の予約・委託の払い出し) は DB に置く (移行の設計 §2.3)。
 *
 * - 取れた: 返した `release` で自分の印だけを外す。 外し忘れても TTL で消える。
 * - 取れなかった (ほかのプロセスが持っている): null。
 * - KVS が無い・落ちている: 取れたものとして扱う (今までどおり自分で処理する)。
 *
 * SRP: 印を取って外すことだけ。
 */
import type { ConcordiaKvs } from "./concordia-kvs.js";
import { hexToken, type SpeedLockName } from "./kvs-schema.js";
import { randomBytes } from "node:crypto";

export interface SpeedLockLease {
  /** KVS で取れたか (false なら KVS が無いので自分で処理する)。 */
  readonly held: boolean;
  release(): Promise<void>;
}

const NOT_HELD: SpeedLockLease = Object.freeze({ held: false, release: async () => undefined });

/** 印を取る。 ほかのプロセスが持っていれば null。 */
export async function acquireSpeedLock(kvs: ConcordiaKvs, name: SpeedLockName, ttlMs: number, token = randomBytes(8).toString("hex")): Promise<SpeedLockLease | null> {
  if (!kvs.enabled || !hexToken(token)) return NOT_HELD;
  // undefined は「KVS の失敗」(fallback)。 取れなかった (false) と分ける。
  const taken = await kvs.call<boolean | undefined>(
    `lock:${name}`,
    (port) => port.setString("speedLock", name, token, { ttlMs, onlyIfAbsent: true }),
    undefined,
  );
  if (taken === undefined) return NOT_HELD;
  if (!taken) return null;
  return {
    held: true,
    release: async () => {
      await kvs.call(`unlock:${name}`, (port) => port.removeIfValue("speedLock", name, token), false);
    },
  };
}
