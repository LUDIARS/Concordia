/**
 * Discord の受付が確かめた依頼者 ID・子会社 ID を、 Cc の起動要求へ渡す控えにする (adapter)。
 *
 * Discord の受付 (フォーラムの投稿者・スラッシュコマンドの実行者・個別相談の依頼者) は Discord が確かめた ID なので、
 * Cc の DB (受付の控え consult_intake_vouchers) に残し、 起動要求には控えの ID だけを載せる。 相談 API の起動は
 * 控えの中身で依頼者を決め、 HTTP の要求に書かれた依頼者 ID は認可に使わない (spec/feature/separate-account-session.md §4)。
 * DB を開いていない (テスト・DB を持たない起動) ときは控えを作らない (相談 API の起動は断られる)。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §4
 */
import { currentDb } from "../db/index.js";
import { ConsultIntakeVouchersRepo } from "../db/consult-intake-repo.js";

export function consultIntakeVoucherField(input: {
  requesterId: string | null | undefined;
  subsidiaryId: string | null | undefined;
  guildId: string | null | undefined;
  channelId: string | null | undefined;
}): { consult_intake_voucher?: string } {
  const requesterId = input.requesterId?.trim();
  if (!requesterId) return {};
  try {
    const id = new ConsultIntakeVouchersRepo(currentDb()).issue({
      platform: "discord",
      requesterId,
      subsidiaryId: input.subsidiaryId ?? null,
      guildId: input.guildId ?? null,
      channelId: input.channelId ?? null,
      nowSec: Math.floor(Date.now() / 1000),
    });
    return { consult_intake_voucher: id };
  } catch {
    return {};
  }
}
