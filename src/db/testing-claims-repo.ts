/**
 * service_test_claims — 「いま何が起動テスト / 再起動中か」 の宣言レジストリ。
 *
 * セッションはサービスの再起動・起動テストを行う前に claim を宣言し、 終わったら
 * release する。 Concordia はこれを正本に交通整備する (同一サービスへの並行テストを
 * 検知して両セッションへ警告 inject、 現況の一覧提供)。
 * claim は強制ロックではなく宣言 (advisory)。 強制は目的でなく、 衝突の可視化が目的。
 */

import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction, queryOne } from "./port/db-port.js";

export interface TestClaimRow {
  id: number;
  service: string;
  session_id: string;
  branch: string | null;
  note: string;
  started_at: number;
  released_at: number | null;
}

/** これより古い未 release の claim は放置とみなして自動失効させる (秒)。 */
export const TEST_CLAIM_TTL_SEC = 60 * 60;

export class TestingClaimsRepo {
  constructor(private readonly db: DbQueryable) {}

  /**
   * claim を宣言する。 同一サービスを他セッションがテスト中なら、 その claim を
   * conflict として返す (宣言自体は成立させる — 交通整備は警告で行う)。
   * 同一セッションの同一サービス既存 claim は上書き (release → 新規)。
   */
  async claim(input: { service: string; session_id: string; branch?: string | null; note?: string; now: number }): Promise<{
    claim: TestClaimRow;
    conflicts: TestClaimRow[];
  }> {
    const cutoff = input.now - TEST_CLAIM_TTL_SEC;
    // 競合の読み取り・自分の旧い claim の解放・新しい claim を 1 つの書き込みのトランザクションで行う。
    return inWriteTransaction(this.db, async (tx) => {
      const conflicts = await tx.query<TestClaimRow>(`SELECT * FROM service_test_claims
           WHERE service = ? AND session_id != ? AND released_at IS NULL AND started_at > ?`, [input.service, input.session_id, cutoff]);
      await tx.exec(`UPDATE service_test_claims SET released_at = ?
           WHERE service = ? AND session_id = ? AND released_at IS NULL`, [input.now, input.service, input.session_id]);
      const claim = (await queryOne<TestClaimRow>(tx, `INSERT INTO service_test_claims (service, session_id, branch, note, started_at)
           VALUES (?, ?, ?, ?, ?) RETURNING *`, [input.service, input.session_id, input.branch ?? null, input.note ?? "", input.now]))!;
      return { claim, conflicts };
    });
  }

  /** release する。 service 省略時はそのセッションの全 claim。 解放件数を返す。 */
  async release(sessionId: string, service: string | null, now: number): Promise<number> {
    if (service) {
      return (await this.db.exec(`UPDATE service_test_claims SET released_at = ?
           WHERE session_id = ? AND service = ? AND released_at IS NULL`, [now, sessionId, service])).changes;
    }
    return (await this.db.exec(`UPDATE service_test_claims SET released_at = ? WHERE session_id = ? AND released_at IS NULL`, [now, sessionId])).changes;
  }

  /** active な claim 一覧 (TTL 内 & 未 release)。 */
  async listActive(now: number): Promise<TestClaimRow[]> {
    return await this.db.query<TestClaimRow>(`SELECT * FROM service_test_claims
         WHERE released_at IS NULL AND started_at > ? ORDER BY started_at DESC`, [now - TEST_CLAIM_TTL_SEC]);
  }

  /** Lifecycle supervision also needs expired-but-unreleased rows so it can ask/release deterministically. */
  async listUnreleased(): Promise<TestClaimRow[]> {
    return await this.db.query<TestClaimRow>(`SELECT * FROM service_test_claims WHERE released_at IS NULL ORDER BY started_at DESC`);
  }

  /** セッションが active な claim を持つか (branch-watch のリマインド抑止に使う)。 */
  async hasActiveClaim(sessionId: string, now: number): Promise<boolean> {
    const row = await queryOne(this.db, `SELECT 1 FROM service_test_claims
         WHERE session_id = ? AND released_at IS NULL AND started_at > ? LIMIT 1`, [sessionId, now - TEST_CLAIM_TTL_SEC]);
    return row !== null;
  }
}
