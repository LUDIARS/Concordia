/**
 * 相談の上限に達した依頼者の印 (F5a。 spec/feature/kvs-signals.md の SPEC-CC-KVS-RATE-LIMIT、
 * spec/feature/org-key-budget.md §6.3 の KVS の行)。
 *
 * - 起動前の判定 (consult-api-budget.ts の admitLaunch) が人の日・月の上限で断ったら、 依頼者の印を KVS に置く
 *   (`consult:limit:<世代>:<理由>:<依頼者の HMAC>`、 INCR と PEXPIRE を 1 つの MULTI)。 TTL は日本時間の次の 0 時から 1 時間後まで
 *   (最長 25 時間)。 次の起動要求は、 印があれば DB を読む前に同じ理由で断る。
 * - 印は「早く断る」のにだけ使う。 KVS の値で通す判断はしない (印が無ければ今までどおり DB で判定する)。
 * - 持ち主が管理の画面で上限・人の行・停止スイッチを変えたら、 印の世代を上げる (`consult:limit:epoch`)。 前の世代の印は
 *   読まれなくなり、 次の判定は DB で行う。 世代のキーが消えても世代 0 に戻るだけで、 印が読まれなくなる側に倒れる。
 * - キーの依頼者は、 管制ごとの KVS の鍵で作った HMAC (kvs-requester-key.ts)。 生の ID は置かない。
 * - KVS が無い・落ちている・鍵が無い: 印を使わない (今までどおり毎回 DB で判定する)。
 *
 * SRP: 印を置く・読む・世代を上げることだけ。
 */
import type { RequesterPlatform } from "../org-budget/requester-hmac.js";
import type { ConcordiaKvs } from "./concordia-kvs.js";
import type { KvsRequesterKey } from "./kvs-requester-key.js";
import { CONSULT_LIMIT_MARK_REASONS, consultLimitMarkId, type ConsultLimitMarkReason } from "./kvs-schema.js";

const HOUR_MS = 3_600_000;
const DAY_MS = 24 * HOUR_MS;
const JST_OFFSET_MS = 9 * HOUR_MS;
/** 世代のキーの TTL (印の最長より長く)。 */
export const CONSULT_LIMIT_EPOCH_TTL_MS = 26 * HOUR_MS;
const MIN_MARK_TTL_MS = 60_000;

/** 印の TTL: 日本時間の次の 0 時から 1 時間後まで (純関数)。 */
export function consultLimitMarkTtlMs(nowMs: number): number {
  const nextMidnight = Math.floor((nowMs + JST_OFFSET_MS) / DAY_MS) * DAY_MS - JST_OFFSET_MS + DAY_MS;
  return Math.min(25 * HOUR_MS, Math.max(MIN_MARK_TTL_MS, nextMidnight - nowMs + HOUR_MS));
}

export function isConsultLimitMarkReason(reason: string): reason is ConsultLimitMarkReason {
  return (CONSULT_LIMIT_MARK_REASONS as readonly string[]).includes(reason);
}

/** consult-api-budget.ts が使う口。 */
export interface ConsultLimitMarkStore {
  /** 印があればその理由。 無い・使えなければ null。 */
  markedReason(platform: RequesterPlatform, requesterId: string): Promise<ConsultLimitMarkReason | null>;
  /** 印を置く。 失敗しても投げない。 */
  mark(reason: ConsultLimitMarkReason, platform: RequesterPlatform, requesterId: string): Promise<void>;
  /** 印の世代を上げる (管理の画面で変えたとき)。 失敗しても投げない。 */
  reset(): Promise<void>;
}

export class KvsConsultLimitMarks implements ConsultLimitMarkStore {
  constructor(
    private readonly kvs: ConcordiaKvs,
    private readonly key: KvsRequesterKey | null,
    private readonly nowMs: () => number = Date.now,
  ) {}

  private hashOf(platform: RequesterPlatform, requesterId: string): string | null {
    if (!this.kvs.enabled || !this.key) return null;
    return this.key.forRequester(platform, requesterId);
  }

  private epoch(): Promise<number | null> {
    return this.kvs.call<number | null>("consult-limit:epoch", (port) => port.readCount("consultLimitEpoch", null), null);
  }

  async markedReason(platform: RequesterPlatform, requesterId: string): Promise<ConsultLimitMarkReason | null> {
    const hash = this.hashOf(platform, requesterId);
    if (hash === null) return null;
    const epoch = await this.epoch();
    if (epoch === null) return null;
    for (const reason of CONSULT_LIMIT_MARK_REASONS) {
      const marks = await this.kvs.call("consult-limit:read", (port) => port.readCount("consultLimitMark", consultLimitMarkId(epoch, reason, hash)), 0);
      if (marks > 0) return reason;
    }
    return null;
  }

  async mark(reason: ConsultLimitMarkReason, platform: RequesterPlatform, requesterId: string): Promise<void> {
    const hash = this.hashOf(platform, requesterId);
    if (hash === null) return;
    const epoch = await this.epoch();
    if (epoch === null) return;
    const ttlMs = consultLimitMarkTtlMs(this.nowMs());
    await this.kvs.call("consult-limit:mark", (port) => port.increment("consultLimitMark", consultLimitMarkId(epoch, reason, hash), { ttlMs }), 0);
  }

  async reset(): Promise<void> {
    if (!this.kvs.enabled) return;
    await this.kvs.call("consult-limit:reset", (port) => port.increment("consultLimitEpoch", null, { ttlMs: CONSULT_LIMIT_EPOCH_TTL_MS }), 0);
  }
}
