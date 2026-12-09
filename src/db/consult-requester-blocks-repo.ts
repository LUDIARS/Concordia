/**
 * 相談を止めた依頼者の印 (consult_requester_block_marks) の読み書き。 依頼者は管制の鍵の HMAC と版で持つ (生の ID を持たない)。
 *
 * - 照合は持っている鍵のうち照合に使える全部の版で行い、 古い版で当たったら書き込みの版へ書き直す (§10.2)。
 * - 照合に使えない版 (鍵が無い・廃止した版) の印が残っていれば、 その platform の依頼者は止める (fail-closed。 §10.2)。
 *   持ち主が印を確かめて消す (`removeMark`) まで続く。
 * - 鍵が無いときは HMAC の印を引けないので、 印が 1 つでもあれば止める (fail-closed)。 旧い生の ID の表 (移行 174) は鍵が無くても引く。
 * - 人ごとの削除 (`eraseForPerson`): 規約違反 (`policy_violation`) の印は HMAC と種類を残して理由の文を消す (持ち主の判断 D12)。
 *   ほかの印は消す。 残した印は止めた日から期限 (retention の `policyViolationBlockDays`) で消える。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §10.2・§10.3・§10.4・D12
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §4
 */
import type Database from "better-sqlite3";
import {
  isValidRequesterId,
  planKeyVersions,
  type KeyVersionState,
  type RequesterHmacKeyring,
  type RequesterPlatform,
} from "../org-budget/requester-hmac.js";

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
  constructor(private readonly db: Database.Database, private readonly keyring: RequesterHmacKeyring | null = null) {}

  list(): ConsultRequesterBlockView[] {
    const marks = (this.db.prepare(`SELECT * FROM consult_requester_block_marks ORDER BY created_at DESC, id DESC`).all() as MarkRow[])
      .map((row): ConsultRequesterBlockView => ({
        id: row.id, platform: row.platform, key_version: row.key_version, reason_kind: row.reason_kind, reason: row.reason,
        created_at: row.created_at, erased_at: row.erased_at,
      }));
    const legacy = this.legacyRows().map((row): ConsultRequesterBlockView => ({
      id: null, platform: row.platform, key_version: null, reason_kind: "other", reason: row.reason, created_at: row.created_at * 1000,
      erased_at: null, legacy_requester_id: row.requester_id,
    }));
    return [...marks, ...legacy];
  }

  /** 止めているか。 照合できない印があれば止める (fail-closed)。 古い版で当たったら書き込みの版へ書き直す。 */
  has(platform: ConsultBlockPlatform, requesterId: string): boolean {
    if (this.db.prepare(`SELECT 1 FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`).get(platform, requesterId)) return true;
    const plan = this.plan();
    if (!plan) return this.countMarks(platform) > 0;
    if (this.unmatchableMarks(platform, plan.matchVersions) > 0) return true;
    if (!isValidRequesterId(platform, requesterId)) return false;
    const digests = plan.matchVersions.map((version) => this.keyring!.digest(version, platform, requesterId));
    const hit = this.findMark(platform, digests.map((digest) => digest.hmac));
    if (!hit) return false;
    if (plan.writeVersion !== null && hit.key_version !== plan.writeVersion) this.rekey(hit, platform, requesterId, plan.writeVersion);
    return true;
  }

  /** 止める。 同じ依頼者なら理由と種類を書き換える (止めた日は最初のまま)。 鍵が無ければ例外。 */
  add(input: { platform: ConsultBlockPlatform; requesterId: string; reason: string; reasonKind?: ConsultBlockReasonKind; nowSec?: number; nowMs?: number }): void {
    const plan = this.plan();
    if (!plan || plan.writeVersion === null) throw new ConsultRequesterBlocksUnavailableError();
    if (!isValidRequesterId(input.platform, input.requesterId)) throw new Error(`invalid requester id for ${input.platform}`);
    const nowMs = input.nowMs ?? (input.nowSec !== undefined ? input.nowSec * 1000 : Date.now());
    const kind = input.reasonKind ?? "other";
    this.db.transaction(() => {
      const digests = plan.matchVersions.map((version) => this.keyring!.digest(version, input.platform, input.requesterId));
      const existing = this.findMark(input.platform, digests.map((digest) => digest.hmac));
      const current = this.keyring!.digest(plan.writeVersion!, input.platform, input.requesterId);
      if (existing) {
        this.db.prepare(`UPDATE consult_requester_block_marks SET hmac = ?, key_version = ?, reason = ?, reason_kind = ?, erased_at = NULL WHERE id = ?`)
          .run(current.hmac, current.version, input.reason, kind, existing.id);
      } else {
        this.db.prepare(`INSERT INTO consult_requester_block_marks (platform, hmac, key_version, reason_kind, reason, created_at) VALUES (?, ?, ?, ?, ?, ?)`)
          .run(input.platform, current.hmac, current.version, kind, input.reason, Math.floor(nowMs));
      }
      this.db.prepare(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`).run(input.platform, input.requesterId);
    })();
  }

  /** 止めるのをやめる (旧い表の行と、 どの版の印も)。 */
  remove(platform: ConsultBlockPlatform, requesterId: string): boolean {
    let removed = this.db.prepare(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`).run(platform, requesterId).changes;
    const hmacs = this.allHmacs(platform, requesterId);
    if (hmacs.length > 0) {
      removed += this.db.prepare(`DELETE FROM consult_requester_block_marks WHERE platform = ? AND hmac IN (SELECT value FROM json_each(?))`)
        .run(platform, JSON.stringify(hmacs)).changes;
    }
    return removed > 0;
  }

  /** 印を行 ID で消す (照合できない版の印を、 持ち主が確かめて消すため)。 */
  removeMark(id: number): boolean {
    return this.db.prepare(`DELETE FROM consult_requester_block_marks WHERE id = ?`).run(id).changes > 0;
  }

  /** 旧い表 (生の ID) の行を HMAC の印へ移す。 鍵が無ければ何もしない。 移した数。 */
  migrateLegacy(): number {
    const plan = this.plan();
    if (!plan || plan.writeVersion === null) return 0;
    const rows = this.legacyRows();
    if (rows.length === 0) return 0;
    let moved = 0;
    this.db.transaction(() => {
      for (const row of rows) {
        if (isValidRequesterId(row.platform, row.requester_id)) {
          const digest = this.keyring!.digest(plan.writeVersion!, row.platform, row.requester_id);
          this.db.prepare(`INSERT INTO consult_requester_block_marks (platform, hmac, key_version, reason_kind, reason, created_at)
            VALUES (?, ?, ?, 'other', ?, ?) ON CONFLICT(platform, hmac) DO NOTHING`)
            .run(row.platform, digest.hmac, digest.version, row.reason, row.created_at * 1000);
          moved += 1;
        }
        // 受付の ID の形でない行は、 受付から来る依頼者と一致しえないので移さずに消す。
        this.db.prepare(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`).run(row.platform, row.requester_id);
      }
    })();
    return moved;
  }

  /** その人の印 (旧い表と HMAC の印)。 書き出しには理由の種類と時刻だけを出す。 */
  exportForPerson(platform: ConsultBlockPlatform, requesterId: string, hmacs: readonly string[]): Array<Record<string, unknown>> {
    const legacy = this.db.prepare(`SELECT created_at FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`)
      .all(platform, requesterId) as Array<{ created_at: number }>;
    const marks = this.marksOf(platform, hmacs);
    return [
      ...legacy.map((row) => ({ reason_kind: "other", created_at: row.created_at * 1000 })),
      ...marks.map((row) => ({ reason_kind: row.reason_kind, created_at: row.created_at, erased_at: row.erased_at })),
    ];
  }

  /**
   * 人ごとの削除。 規約違反の印は理由の文を消して残し (D12)、 ほかは消す。 旧い表の行は種類が分からないので消す。
   * 触った行の数と、 残した印を返す。 呼び出し側のトランザクションの中で呼ぶ。
   */
  eraseForPerson(platform: ConsultBlockPlatform, requesterId: string, hmacs: readonly string[], nowMs: number): { changed: number; retained: RetainedBlockMark[] } {
    let changed = this.db.prepare(`DELETE FROM consult_requester_blocks WHERE platform = ? AND requester_id = ?`).run(platform, requesterId).changes;
    const retained: RetainedBlockMark[] = [];
    for (const row of this.marksOf(platform, hmacs)) {
      if (row.reason_kind === "policy_violation") {
        changed += this.db.prepare(`UPDATE consult_requester_block_marks SET reason = '', erased_at = COALESCE(erased_at, ?) WHERE id = ?`)
          .run(Math.floor(nowMs), row.id).changes;
        retained.push({ reason_kind: row.reason_kind, created_at: row.created_at });
      } else {
        changed += this.db.prepare(`DELETE FROM consult_requester_block_marks WHERE id = ?`).run(row.id).changes;
      }
    }
    return { changed, retained };
  }

  /** 規約違反の印を、 止めた日から期限 (cutoffMs より前) で消す。 */
  purgePolicyViolationsOlderThan(cutoffMs: number, limit: number): number {
    return Number(this.db.prepare(`
      DELETE FROM consult_requester_block_marks WHERE id IN (
        SELECT id FROM consult_requester_block_marks WHERE reason_kind = 'policy_violation' AND created_at < ? ORDER BY id LIMIT ?)
    `).run(Math.floor(cutoffMs), Math.max(1, Math.floor(limit))).changes ?? 0);
  }

  private plan(): ReturnType<typeof planKeyVersions> | null {
    if (!this.keyring) return null;
    const loaded = this.keyring.versions();
    const states = this.db.prepare(`SELECT version, state FROM org_budget_hmac_keys ORDER BY version`).all() as KeyVersionState[];
    // 起動時の登録 (syncKeyVersions) より前でも使えるよう、 状態の行が無い版は「有効」とみなす。
    const known = new Set(states.map((row) => row.version));
    const merged = [...states, ...loaded.filter((version) => !known.has(version)).map((version): KeyVersionState => ({ version, state: "active" }))];
    return planKeyVersions(merged, loaded);
  }

  private allHmacs(platform: ConsultBlockPlatform, requesterId: string): string[] {
    if (!this.keyring || !isValidRequesterId(platform, requesterId)) return [];
    return this.keyring.versions().map((version) => this.keyring!.digest(version, platform, requesterId).hmac);
  }

  private findMark(platform: ConsultBlockPlatform, hmacs: readonly string[]): MarkRow | null {
    return this.marksOf(platform, hmacs)[0] ?? null;
  }

  private marksOf(platform: ConsultBlockPlatform, hmacs: readonly string[]): MarkRow[] {
    if (hmacs.length === 0) return [];
    return this.db.prepare(`SELECT * FROM consult_requester_block_marks WHERE platform = ? AND hmac IN (SELECT value FROM json_each(?)) ORDER BY key_version DESC, id`)
      .all(platform, JSON.stringify(hmacs)) as MarkRow[];
  }

  private rekey(mark: MarkRow, platform: ConsultBlockPlatform, requesterId: string, version: number): void {
    const digest = this.keyring!.digest(version, platform, requesterId);
    this.db.transaction(() => {
      const clash = this.db.prepare(`SELECT id FROM consult_requester_block_marks WHERE platform = ? AND hmac = ?`).get(platform, digest.hmac) as { id: number } | undefined;
      if (clash) this.db.prepare(`DELETE FROM consult_requester_block_marks WHERE id = ?`).run(clash.id);
      this.db.prepare(`UPDATE consult_requester_block_marks SET hmac = ?, key_version = ? WHERE id = ?`).run(digest.hmac, digest.version, mark.id);
    })();
  }

  private countMarks(platform: ConsultBlockPlatform): number {
    return (this.db.prepare(`SELECT COUNT(*) AS n FROM consult_requester_block_marks WHERE platform = ?`).get(platform) as { n: number }).n;
  }

  private unmatchableMarks(platform: ConsultBlockPlatform, matchVersions: readonly number[]): number {
    return (this.db.prepare(`SELECT COUNT(*) AS n FROM consult_requester_block_marks WHERE platform = ? AND key_version NOT IN (SELECT value FROM json_each(?))`)
      .get(platform, JSON.stringify(matchVersions)) as { n: number }).n;
  }

  private legacyRows(): LegacyRow[] {
    return this.db.prepare(`SELECT * FROM consult_requester_blocks ORDER BY created_at DESC`).all() as LegacyRow[];
  }
}
