/**
 * 端末の鍵 (owner_device_keys) のユースケース。
 *
 * - 発行時のみ平文を 1 回返し、DB には SHA-256 ハッシュのみを保存する。
 * - 一覧・失効・照合結果・警告ログ・通知に平文もハッシュも出さない (CC-UL-INV-13)。
 * - 連続して鍵が一致しない (または失効済み鍵が使われた) ときは警告ログと持ち主向け通知フックを呼ぶ。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { createChildLogger } from "../shared/logger.js";
import {
  DEFAULT_CONSECUTIVE_MISMATCH_THRESHOLD,
  OwnerDeviceKeyNotFoundError,
  evaluateDeviceKeyVerification,
  generateOwnerDeviceKeyId,
  generateOwnerDeviceKeyPlaintext,
  hashOwnerDeviceKey,
  normalizeDeviceKeyName,
  toPublicDeviceKeyView,
  type DeviceKeyRejectionReason,
  type DeviceKeyVerificationResult,
  type OwnerDeviceKeyPublicView,
} from "./device-key-domain.js";
import type { OwnerDeviceKeysStore } from "./device-key-repo.js";

const log = createChildLogger("owner-device-keys");

export interface ConsecutiveMismatchEvent {
  readonly count: number;
  readonly reason: DeviceKeyRejectionReason;
  readonly endpoint: string | null;
}

export interface IssueOwnerDeviceKeyResult {
  readonly key: OwnerDeviceKeyPublicView;
  readonly plaintext: string;
}

export interface OwnerDeviceKeysServiceOptions {
  readonly store: OwnerDeviceKeysStore;
  readonly now?: () => number;
  readonly generateId?: () => string;
  readonly generatePlaintext?: () => string;
  readonly consecutiveMismatchThreshold?: number;
  /** 連続不一致時に持ち主へ知らせる任意フック (鍵の平文は絶対に渡さない)。 */
  readonly onConsecutiveMismatch?: (event: ConsecutiveMismatchEvent) => Promise<void> | void;
}

export class OwnerDeviceKeysService {
  private readonly now: () => number;
  private readonly generateId: () => string;
  private readonly generatePlaintext: () => string;
  private readonly mismatchThreshold: number;
  private consecutiveFailures = 0;

  constructor(private readonly deps: OwnerDeviceKeysServiceOptions) {
    this.now = deps.now ?? Date.now;
    this.generateId = deps.generateId ?? generateOwnerDeviceKeyId;
    this.generatePlaintext = deps.generatePlaintext ?? generateOwnerDeviceKeyPlaintext;
    this.mismatchThreshold = Math.max(1, deps.consecutiveMismatchThreshold ?? DEFAULT_CONSECUTIVE_MISMATCH_THRESHOLD);
  }

  async list(): Promise<OwnerDeviceKeyPublicView[]> {
    const rows = await this.deps.store.list();
    return rows.map(toPublicDeviceKeyView);
  }

  async issue(rawName: unknown): Promise<IssueOwnerDeviceKeyResult> {
    const name = normalizeDeviceKeyName(rawName);
    const id = this.generateId();
    const plaintext = this.generatePlaintext();
    const keyHash = hashOwnerDeviceKey(plaintext);
    const issuedAt = Math.floor(this.now());

    const stored = await this.deps.store.insert({
      id,
      name,
      key_hash: keyHash,
      issued_at: issuedAt,
      revoked_at: null,
      last_used_at: null,
    });

    log.info({ key_id: stored.id, name: stored.name }, "owner device key issued");
    return {
      key: toPublicDeviceKeyView(stored),
      plaintext,
    };
  }

  async revoke(id: string): Promise<OwnerDeviceKeyPublicView> {
    const trimmed = id.trim();
    if (!trimmed) throw new OwnerDeviceKeyNotFoundError(id);
    const updated = await this.deps.store.revoke(trimmed, Math.floor(this.now()));
    if (!updated) throw new OwnerDeviceKeyNotFoundError(trimmed);
    log.info({ key_id: updated.id, name: updated.name }, "owner device key revoked");
    return toPublicDeviceKeyView(updated);
  }

  async verify(
    presented: string | null | undefined,
    context: { readonly endpoint?: string } = {},
  ): Promise<DeviceKeyVerificationResult> {
    const rows = await this.deps.store.list();
    const decision = evaluateDeviceKeyVerification(presented, rows);
    if (decision.ok) {
      this.consecutiveFailures = 0;
      const nowMs = Math.floor(this.now());
      try {
        await this.deps.store.touchLastUsed(decision.key.id, nowMs);
      } catch {
        // 最終利用時刻の更新失敗で認証済み操作を失敗させない。
      }
      return {
        ok: true,
        key: { ...decision.key, last_used_at: nowMs },
      };
    }

    const endpoint = context.endpoint ?? null;
    if (decision.reason === "invalid" || decision.reason === "revoked") {
      this.consecutiveFailures += 1;
      const count = this.consecutiveFailures;
      log.warn(
        { reason: decision.reason, endpoint, consecutive_failures: count },
        "owner device key verification failed",
      );
      if (count >= this.mismatchThreshold && count % this.mismatchThreshold === 0) {
        await this.notifyConsecutiveMismatchBestEffort({
          count,
          reason: decision.reason,
          endpoint,
        });
      }
    }
    return decision;
  }

  private async notifyConsecutiveMismatchBestEffort(event: ConsecutiveMismatchEvent): Promise<void> {
    if (!this.deps.onConsecutiveMismatch) return;
    try {
      await this.deps.onConsecutiveMismatch(event);
    } catch {
      log.warn({ count: event.count, reason: event.reason }, "owner device key mismatch notification failed");
    }
  }
}
