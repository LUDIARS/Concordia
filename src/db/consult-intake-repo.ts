/**
 * 相談の受付の控え (consult_intake_vouchers) と、 相談を止めた依頼者 (consult_requester_blocks) の読み書き。
 * 判定 (使えるか・止めているか) は呼び出し側の純関数が行い、 ここは行の出し入れだけをする。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §4
 */
import { randomBytes } from "node:crypto";
import type Database from "better-sqlite3";

export type ConsultIntakePlatform = "discord" | "slack";

export interface ConsultIntakeVoucher {
  id: string;
  platform: ConsultIntakePlatform;
  requester_id: string;
  subsidiary_id: string | null;
  guild_id: string | null;
  channel_id: string | null;
  created_at: number;
  expires_at: number;
  redeemed_at: number | null;
}

/** 控えの有効期間 (秒)。 受付から起動要求までの間だけ使う。 */
export const CONSULT_INTAKE_VOUCHER_TTL_SEC = 10 * 60;
/** 使い終わった・期限切れの控えを消すまでの時間 (秒)。 */
export const CONSULT_INTAKE_VOUCHER_KEEP_SEC = 24 * 60 * 60;

export class ConsultIntakeVouchersRepo {
  constructor(private readonly db: Database.Database) {}

  issue(input: {
    platform: ConsultIntakePlatform;
    requesterId: string;
    subsidiaryId: string | null;
    guildId: string | null;
    channelId: string | null;
    nowSec: number;
  }): string {
    const id = randomBytes(24).toString("base64url");
    this.db.prepare(`INSERT INTO consult_intake_vouchers
      (id, platform, requester_id, subsidiary_id, guild_id, channel_id, created_at, expires_at, redeemed_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, NULL)`)
      .run(id, input.platform, input.requesterId, input.subsidiaryId, input.guildId, input.channelId,
        input.nowSec, input.nowSec + CONSULT_INTAKE_VOUCHER_TTL_SEC);
    this.purge(input.nowSec);
    return id;
  }

  /** 控えを 1 回だけ使う。 未使用で期限内なら使った印を付けて返す。 それ以外は null。 */
  redeem(id: string, nowSec: number): ConsultIntakeVoucher | null {
    const tx = this.db.transaction(() => {
      const row = this.db.prepare(`SELECT * FROM consult_intake_vouchers WHERE id = ?`).get(id) as ConsultIntakeVoucher | undefined;
      if (!row || row.redeemed_at !== null || row.expires_at <= nowSec) return null;
      this.db.prepare(`UPDATE consult_intake_vouchers SET redeemed_at = ? WHERE id = ? AND redeemed_at IS NULL`).run(nowSec, id);
      return { ...row, redeemed_at: nowSec };
    });
    return tx();
  }

  purge(nowSec: number): number {
    return this.db.prepare(`DELETE FROM consult_intake_vouchers WHERE expires_at < ?`)
      .run(nowSec - CONSULT_INTAKE_VOUCHER_KEEP_SEC).changes;
  }
}

export interface ConsultRequesterBlock {
  platform: ConsultIntakePlatform;
  requester_id: string;
  reason: string;
  created_at: number;
}

export class ConsultRequesterBlocksRepo {
  constructor(private readonly db: Database.Database) {}

  list(): ConsultRequesterBlock[] {
    return this.db.prepare(`SELECT * FROM consult_requester_blocks ORDER BY created_at DESC`).all() as ConsultRequesterBlock[];
  }

  has(platform: ConsultIntakePlatform, requesterId: string): boolean {
    return this.db.prepare(`SELECT 1 FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`)
      .get(platform, requesterId) !== undefined;
  }

  add(input: { platform: ConsultIntakePlatform; requesterId: string; reason: string; nowSec: number }): void {
    this.db.prepare(`INSERT INTO consult_requester_blocks (platform, requester_id, reason, created_at) VALUES (?, ?, ?, ?)
      ON CONFLICT(platform, requester_id) DO UPDATE SET reason = excluded.reason`)
      .run(input.platform, input.requesterId, input.reason, input.nowSec);
  }

  remove(platform: ConsultIntakePlatform, requesterId: string): boolean {
    return this.db.prepare(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`)
      .run(platform, requesterId).changes > 0;
  }
}
