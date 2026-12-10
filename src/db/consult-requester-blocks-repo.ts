/**
 * 相談を止めた依頼者の印 (consult_requester_block_marks) の読み書き。 依頼者は管制の鍵の HMAC と版で持つ (生の ID を持たない)。
 *
 * - 照合は持っている鍵のうち照合に使える全部の版で行い、 古い版で当たったら書き込みの版へ書き直す (§10.2)。
 * - 照合に使えない版 (鍵が無い・廃止した版) の印が残っていれば、 その platform の依頼者は止める (fail-closed。 §10.2)。
 *   持ち主が印を確かめて消す (`removeMark`) まで続く。
 * - 鍵が無いときは HMAC の印を引けないので、 印が 1 つでもあれば止める (fail-closed)。 旧い生の ID の表 (移行 174) は鍵が無くても引く。
 * - 非同期の DB の口 (spec/design/db-port.md) の上で読み書きする。 書き直し・追加・旧い表からの移し替えは 1 つの書き込みの
 *   トランザクションで行い、 その中では DB と HMAC (同期の計算) だけを行う。
 * - 人ごとの削除 (consult-requester-blocks-person.ts の `eraseConsultBlocksForPerson`): 規約違反 (`policy_violation`) の印は HMAC と種類を残して理由の文を消す (持ち主の判断 D12)。
 *   ほかの印は消す。 残した印は止めた日から期限 (retention の `policyViolationBlockDays`) で消える。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §10.2・§10.3・§10.4・D12
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §4
 */
import { dialectOf } from "./port/dialect.js";
import {
  isValidRequesterId,
  planKeyVersions,
  type KeyVersionState,
  type RequesterHmacKeyring,
  type RequesterPlatform,
} from "../org-budget/requester-hmac.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";

export type ConsultBlockPlatform = RequesterPlatform;
export type ConsultBlockReasonKind = "policy_violation" | "other";
export const CONSULT_BLOCK_REASON_KINDS: readonly ConsultBlockReasonKind[] = ["policy_violation", "other"];

/** 管理の一覧に出す形。 HMAC の値と生の ID は出さない (旧い表の行だけは生の ID を持つ)。 */
export interface ConsultRequesterBlockView {
  /** HMAC の印の行 ID。 旧い表の行は null。 */
  id: number | null;
  platform: ConsultBlockPlatform;
  key_version: number | null;
  reason_kind: ConsultBlockReasonKind;
  reason: string;
  /** ms。 */
  created_at: number;
  /** 人ごとの削除の後に残した印なら削除の時刻 (ms)。 */
  erased_at: number | null;
  /** 旧い表 (生の ID) の行。 鍵がある起動で HMAC の印へ移る。 */
  legacy_requester_id?: string;
}

/** 人ごとの削除の後も残した印。 */
export interface RetainedBlockMark {
  reason_kind: ConsultBlockReasonKind;
  /** 止めた時刻 (ms)。 消える日はこれに期限を足す。 */
  created_at: number;
}

export class ConsultRequesterBlocksUnavailableError extends Error {
  constructor() {
    super("consult requester blocks need the org budget hmac key (CONCORDIA_ORG_BUDGET_HMAC_KEYS)");
  }
}

interface MarkRow {
  id: number;
  platform: ConsultBlockPlatform;
  hmac: string;
  key_version: number;
  reason_kind: ConsultBlockReasonKind;
  reason: string;
  created_at: number;
  erased_at: number | null;
}

interface LegacyRow {
  platform: ConsultBlockPlatform;
  requester_id: string;
  reason: string;
  created_at: number;
}

export class ConsultRequesterBlocksRepo {
  constructor(private readonly db: DbQueryable, private readonly keyring: RequesterHmacKeyring | null = null) {}

  async list(): Promise<ConsultRequesterBlockView[]> {
    const marks = (await this.db.query<MarkRow>(`SELECT * FROM consult_requester_block_marks ORDER BY created_at DESC, id DESC`))
      .map((row): ConsultRequesterBlockView => ({
        id: row.id, platform: row.platform, key_version: row.key_version, reason_kind: row.reason_kind, reason: row.reason,
        created_at: row.created_at, erased_at: row.erased_at,
      }));
    const legacy = (await legacyRows(this.db)).map((row): ConsultRequesterBlockView => ({
      id: null, platform: row.platform, key_version: null, reason_kind: "other", reason: row.reason, created_at: row.created_at * 1000,
      erased_at: null, legacy_requester_id: row.requester_id,
    }));
    return [...marks, ...legacy];
  }

  /** 止めているか。 照合できない印があれば止める (fail-closed)。 古い版で当たったら書き込みの版へ書き直す。 */
  async has(platform: ConsultBlockPlatform, requesterId: string): Promise<boolean> {
    if (await queryOne(this.db, `SELECT 1 AS hit FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`, [platform, requesterId])) return true;
    const plan = await this.plan(this.db);
    if (!plan) return (await countMarks(this.db, platform)) > 0;
    if ((await unmatchableMarks(this.db, platform, plan.matchVersions)) > 0) return true;
    if (!isValidRequesterId(platform, requesterId)) return false;
    const hmacs = plan.matchVersions.map((version) => this.keyring!.digest(version, platform, requesterId).hmac);
    const hit = await findMark(this.db, platform, hmacs);
    if (!hit) return false;
    if (plan.writeVersion !== null && hit.key_version !== plan.writeVersion) await this.rekey(platform, requesterId, hmacs, plan.writeVersion);
    return true;
  }

  /** 止める。 同じ依頼者なら理由と種類を書き換える (止めた日は最初のまま)。 鍵が無ければ例外。 */
  async add(input: { platform: ConsultBlockPlatform; requesterId: string; reason: string; reasonKind?: ConsultBlockReasonKind; nowSec?: number; nowMs?: number }): Promise<void> {
    const keyring = this.keyring;
    if (!keyring) throw new ConsultRequesterBlocksUnavailableError();
    if (!isValidRequesterId(input.platform, input.requesterId)) throw new Error(`invalid requester id for ${input.platform}`);
    const nowMs = input.nowMs ?? (input.nowSec !== undefined ? input.nowSec * 1000 : Date.now());
    const kind = input.reasonKind ?? "other";
    await inWriteTransaction(this.db, async (tx) => {
      const plan = await this.plan(tx);
      if (!plan || plan.writeVersion === null) throw new ConsultRequesterBlocksUnavailableError();
      const digests = plan.matchVersions.map((version) => keyring.digest(version, input.platform, input.requesterId));
      const existing = await findMark(tx, input.platform, digests.map((digest) => digest.hmac));
      const current = keyring.digest(plan.writeVersion, input.platform, input.requesterId);
      if (existing) {
        await tx.exec(`UPDATE consult_requester_block_marks SET hmac = ?, key_version = ?, reason = ?, reason_kind = ?, erased_at = NULL WHERE id = ?`,
          [current.hmac, current.version, input.reason, kind, existing.id]);
      } else {
        await tx.exec(`INSERT INTO consult_requester_block_marks (platform, hmac, key_version, reason_kind, reason, created_at) VALUES (?, ?, ?, ?, ?, ?)`,
          [input.platform, current.hmac, current.version, kind, input.reason, Math.floor(nowMs)]);
      }
      await tx.exec(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`, [input.platform, input.requesterId]);
    });
  }

  /** 止めるのをやめる (旧い表の行と、 どの版の印も)。 */
  async remove(platform: ConsultBlockPlatform, requesterId: string): Promise<boolean> {
    const hmacs = this.allHmacs(platform, requesterId);
    return inWriteTransaction(this.db, async (tx) => {
      let removed = (await tx.exec(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`, [platform, requesterId])).changes;
      if (hmacs.length > 0) {
        removed += (await tx.exec(`DELETE FROM consult_requester_block_marks WHERE platform = ? AND hmac IN (${dialectOf(tx).jsonEachText()})`,
          [platform, JSON.stringify(hmacs)])).changes;
      }
      return removed > 0;
    });
  }

  /** 印を行 ID で消す (照合できない版の印を、 持ち主が確かめて消すため)。 */
  async removeMark(id: number): Promise<boolean> {
    return (await this.db.exec(`DELETE FROM consult_requester_block_marks WHERE id = ?`, [id])).changes > 0;
  }

  /** 旧い表 (生の ID) の行を HMAC の印へ移す。 鍵が無ければ何もしない。 移した数。 */
  async migrateLegacy(): Promise<number> {
    const keyring = this.keyring;
    if (!keyring) return 0;
    return inWriteTransaction(this.db, async (tx) => {
      const plan = await this.plan(tx);
      if (!plan || plan.writeVersion === null) return 0;
      let moved = 0;
      for (const row of await legacyRows(tx)) {
        if (isValidRequesterId(row.platform, row.requester_id)) {
          const digest = keyring.digest(plan.writeVersion, row.platform, row.requester_id);
          await tx.exec(`INSERT INTO consult_requester_block_marks (platform, hmac, key_version, reason_kind, reason, created_at)
            VALUES (?, ?, ?, 'other', ?, ?) ON CONFLICT(platform, hmac) DO NOTHING`,
          [row.platform, digest.hmac, digest.version, row.reason, row.created_at * 1000]);
          moved += 1;
        }
        // 受付の ID の形でない行は、 受付から来る依頼者と一致しえないので移さずに消す。
        await tx.exec(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`, [row.platform, row.requester_id]);
      }
      return moved;
    });
  }

  /** 規約違反の印を、 止めた日から期限 (cutoffMs より前) で消す。 */
  async purgePolicyViolationsOlderThan(cutoffMs: number, limit: number): Promise<number> {
    return (await this.db.exec(`
      DELETE FROM consult_requester_block_marks WHERE id IN (
        SELECT id FROM consult_requester_block_marks WHERE reason_kind = 'policy_violation' AND created_at < ? ORDER BY id LIMIT ?)
    `, [Math.floor(cutoffMs), Math.max(1, Math.floor(limit))])).changes;
  }

  private async plan(db: DbQueryable): Promise<ReturnType<typeof planKeyVersions> | null> {
    if (!this.keyring) return null;
    const loaded = this.keyring.versions();
    const states = await db.query<KeyVersionState>(`SELECT version, state FROM org_budget_hmac_keys ORDER BY version`);
    // 起動時の登録 (syncKeyVersions) より前でも使えるよう、 状態の行が無い版は「有効」とみなす。
    const known = new Set(states.map((row) => row.version));
    const merged = [...states, ...loaded.filter((version) => !known.has(version)).map((version): KeyVersionState => ({ version, state: "active" }))];
    return planKeyVersions(merged, loaded);
  }

  private allHmacs(platform: ConsultBlockPlatform, requesterId: string): string[] {
    if (!this.keyring || !isValidRequesterId(platform, requesterId)) return [];
    return this.keyring.versions().map((version) => this.keyring!.digest(version, platform, requesterId).hmac);
  }

  /** 古い版で当たった印を書き込みの版へ書き直す (1 つの書き込みのトランザクションで読み直してから)。 */
  private async rekey(platform: ConsultBlockPlatform, requesterId: string, hmacs: readonly string[], version: number): Promise<void> {
    const digest = this.keyring!.digest(version, platform, requesterId);
    await inWriteTransaction(this.db, async (tx) => {
      const mark = await findMark(tx, platform, hmacs);
      if (!mark || mark.key_version === version) return;
      const clash = await queryOne<{ id: number }>(tx, `SELECT id FROM consult_requester_block_marks WHERE platform = ? AND hmac = ?`, [platform, digest.hmac]);
      if (clash && clash.id !== mark.id) await tx.exec(`DELETE FROM consult_requester_block_marks WHERE id = ?`, [clash.id]);
      await tx.exec(`UPDATE consult_requester_block_marks SET hmac = ?, key_version = ? WHERE id = ?`, [digest.hmac, digest.version, mark.id]);
    });
  }
}

async function findMark(db: DbQueryable, platform: ConsultBlockPlatform, hmacs: readonly string[]): Promise<MarkRow | null> {
  if (hmacs.length === 0) return null;
  return await queryOne<MarkRow>(db,
    `SELECT * FROM consult_requester_block_marks WHERE platform = ? AND hmac IN (${dialectOf(db).jsonEachText()}) ORDER BY key_version DESC, id`,
    [platform, JSON.stringify(hmacs)]);
}

async function countMarks(db: DbQueryable, platform: ConsultBlockPlatform): Promise<number> {
  return Number((await queryOne<{ n: number }>(db, `SELECT COUNT(*) AS n FROM consult_requester_block_marks WHERE platform = ?`, [platform]))?.n ?? 0);
}

async function unmatchableMarks(db: DbQueryable, platform: ConsultBlockPlatform, matchVersions: readonly number[]): Promise<number> {
  return Number((await queryOne<{ n: number }>(db,
    `SELECT COUNT(*) AS n FROM consult_requester_block_marks WHERE platform = ? AND key_version NOT IN (${dialectOf(db).jsonEachInteger()})`,
    [platform, JSON.stringify(matchVersions)]))?.n ?? 0);
}

async function legacyRows(db: DbQueryable): Promise<LegacyRow[]> {
  return await db.query<LegacyRow>(`SELECT * FROM consult_requester_blocks ORDER BY created_at DESC`);
}
