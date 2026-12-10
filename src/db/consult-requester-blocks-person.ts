/**
 * 止めた依頼者の印の、 人ごとの書き出しと削除 (spec/feature/org-key-budget.md SPEC-CC-ORG-KEY-BUDGET §10.4・D12)。
 *
 * 個人データの書き出し・削除 (personal-data-repo) が、 ほかの表と同じトランザクションの中で口から呼ぶ。
 * 照合・追加・期限での消去は consult-requester-blocks-repo (同じく口の上)。
 *
 * - 書き出しには理由の種類と時刻だけを出す。
 * - 削除: 規約違反 (`policy_violation`) の印は HMAC と種類を残して理由の文を消す (持ち主の判断 D12)。
 *   ほかの印は消す。 旧い表 (生の ID) の行は種類が分からないので消す。
 *
 * SRP: 止めた依頼者の印の、 人ごとの SQL だけ。 HMAC を作るのは呼び出し側。
 */
import { dialectOf } from "./port/dialect.js";
import type { ConsultBlockPlatform, ConsultBlockReasonKind, RetainedBlockMark } from "./consult-requester-blocks-repo.js";
import type { DbQueryable } from "./port/types.js";

interface PersonMarkRow {
  id: number;
  reason_kind: ConsultBlockReasonKind;
  created_at: number;
  erased_at: number | null;
}

async function marksOf(db: DbQueryable, platform: ConsultBlockPlatform, hmacs: readonly string[]): Promise<PersonMarkRow[]> {
  if (hmacs.length === 0) return [];
  return await db.query<PersonMarkRow>(
    `SELECT id, reason_kind, created_at, erased_at FROM consult_requester_block_marks
      WHERE platform = ? AND hmac IN (${dialectOf(db).jsonEachText()}) ORDER BY key_version DESC, id`,
    [platform, JSON.stringify(hmacs)],
  );
}

/** その人の印 (旧い表と HMAC の印)。 */
export async function exportConsultBlocksForPerson(
  db: DbQueryable, platform: ConsultBlockPlatform, requesterId: string, hmacs: readonly string[],
): Promise<Array<Record<string, unknown>>> {
  const legacy = await db.query<{ created_at: number }>(
    `SELECT created_at FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`, [platform, requesterId]);
  const marks = await marksOf(db, platform, hmacs);
  return [
    ...legacy.map((row) => ({ reason_kind: "other", created_at: row.created_at * 1000 })),
    ...marks.map((row) => ({ reason_kind: row.reason_kind, created_at: row.created_at, erased_at: row.erased_at })),
  ];
}

/** 人ごとの削除。 触った行の数と、 残した印を返す。 呼び出し側のトランザクションの中で呼ぶ。 */
export async function eraseConsultBlocksForPerson(
  tx: DbQueryable, platform: ConsultBlockPlatform, requesterId: string, hmacs: readonly string[], nowMs: number,
): Promise<{ changed: number; retained: RetainedBlockMark[] }> {
  let changed = (await tx.exec(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`, [platform, requesterId])).changes;
  const retained: RetainedBlockMark[] = [];
  for (const row of await marksOf(tx, platform, hmacs)) {
    if (row.reason_kind === "policy_violation") {
      changed += (await tx.exec(
        `UPDATE consult_requester_block_marks SET reason = '', erased_at = COALESCE(erased_at, ?) WHERE id = ?`,
        [Math.floor(nowMs), row.id],
      )).changes;
      retained.push({ reason_kind: row.reason_kind, created_at: row.created_at });
    } else {
      changed += (await tx.exec(`DELETE FROM consult_requester_block_marks WHERE id = ?`, [row.id])).changes;
    }
  }
  return { changed, retained };
}
