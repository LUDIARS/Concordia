/**
 * 相談の受付の控え (consult_intake_vouchers) の読み書き。 止めた依頼者の印は consult-requester-blocks-repo。
 * 判定 (使えるか・止めているか) は呼び出し側の純関数が行い、 ここは行の出し入れだけをする。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §4
 */
import { randomBytes } from "node:crypto";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";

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
  constructor(private readonly db: DbQueryable) {}

  async issue(input: {
    platform: ConsultIntakePlatform;
    requesterId: string;
    subsidiaryId: string | null;
    guildId: string | null;
    channelId: string | null;
    nowSec: number;
  }): Promise<string> {
    const id = randomBytes(24).toString("base64url");
    await this.db.exec(`INSERT INTO consult_intake_vouchers
      (id, platform, requester_id, subsidiary_id, guild_id, channel_id, created_at, expires_at, redeemed_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, NULL)`,
    [id, input.platform, input.requesterId, input.subsidiaryId, input.guildId, input.channelId,
      input.nowSec, input.nowSec + CONSULT_INTAKE_VOUCHER_TTL_SEC]);
    await this.purge(input.nowSec);
    return id;
  }

  /** 控えを 1 回だけ使う。 未使用で期限内なら使った印を付けて返す。 それ以外は null。 */
  async redeem(id: string, nowSec: number): Promise<ConsultIntakeVoucher | null> {
    return inWriteTransaction(this.db, async (tx) => {
      const row = await queryOne<ConsultIntakeVoucher>(tx, `SELECT * FROM consult_intake_vouchers WHERE id = ?`, [id]);
      if (!row || row.redeemed_at !== null || row.expires_at <= nowSec) return null;
      // 同時に使われたときは印を付けられた方だけが使える (1 回だけ)。
      const marked = await tx.exec(`UPDATE consult_intake_vouchers SET redeemed_at = ? WHERE id = ? AND redeemed_at IS NULL`, [nowSec, id]);
      return marked.changes === 1 ? { ...row, redeemed_at: nowSec } : null;
    });
  }

  async purge(nowSec: number): Promise<number> {
    return (await this.db.exec(`DELETE FROM consult_intake_vouchers WHERE expires_at < ?`,
      [nowSec - CONSULT_INTAKE_VOUCHER_KEEP_SEC])).changes;
  }
}

/**
 * 止めた依頼者は HMAC の印で持つ (移行 176、 spec/feature/org-key-budget.md §10.3・D12)。 読み書きは consult-requester-blocks-repo。
 * 呼び出し側の import を変えないため、 ここからも出す。
 */
export {
  ConsultRequesterBlocksRepo,
  ConsultRequesterBlocksUnavailableError,
  type ConsultBlockReasonKind,
  type ConsultRequesterBlockView,
} from "./consult-requester-blocks-repo.js";
