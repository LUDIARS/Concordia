/**
 * 組織キー予算の表の、 人ごとの書き出しと削除 (spec/feature/org-key-budget.md SPEC-CC-ORG-KEY-BUDGET §10.4)。
 *
 * 予算の表は依頼者を HMAC でしか持たないので、 呼び出し側が本人の ID から全部の鍵の版で作った HMAC を渡す。
 * HMAC のひも付けから依頼者の行 (`person:<id>`) を引き、 その行に属する上書き・集計・管理の記録の印をたどる。
 *
 * 削除の扱い:
 * - ひも付けは消す。 依頼者の行は、 ほかのひも付けが無ければ消し、 残るなら表示名を消す。
 * - 依頼者の行を消したときは、 その人の上書き (`org_budget_limits`)・人の段の集計 (`org_budget_usage`) を消し、
 *   予約・台帳の人の段を外し (`redacted`)、 止めた記録の段と管理の記録の対象の印を `redacted` にする。
 *   依頼者の行が残る (別の platform のひも付けがある = 持ち主が同じ人とまとめた) ときは、 その行の予算の判定を保つため
 *   集計と上書きは残す。
 * - 予約・台帳・止めた記録の依頼者の HMAC は、 渡した HMAC に当たる行を `redacted` にする (会社・組織の額は残す)。
 *
 * 呼び出し側のトランザクションの中で口から呼ぶ (自分ではトランザクションを張らない)。
 *
 * SRP: 予算の表の人ごとの SQL だけ。 HMAC を作るのは呼び出し側、 応答の組み立ては privacy の API。
 */
import { dialectOf } from "./port/dialect.js";
import { argsOf } from "./port/named-args.js";
import { queryOne } from "./port/db-port.js";
import type { DbParams, DbQueryable } from "./port/types.js";
import { REDACTED_SUBJECT_TIER } from "../org-budget/budget-usage-cells.js";

/** 予算の表の、 人ごとに書き出し・削除する保管庫。 */
export const ORG_BUDGET_PERSON_STORES = [
  "org_budget_person_links",
  "org_budget_people",
  "org_budget_limits",
  "org_budget_usage",
  "org_budget_reservations",
  "org_budget_ledger",
  "org_budget_refusals",
  "org_budget_admin_log",
] as const;
export type OrgBudgetPersonStore = (typeof ORG_BUDGET_PERSON_STORES)[number];

/** 依頼者の印を消したあとの値 (予約・台帳)。 止めた記録は一意の制約があるので `redacted:<行 ID>` にする。 */
export const REDACTED_REQUESTER = "redacted";

type Rows = Array<Record<string, unknown>>;

const list = (values: readonly string[]): string => JSON.stringify(values);

export class OrgBudgetPersonalDataRepo {
  constructor(private readonly db: DbQueryable) {}

  async exportByHmacs(hmacs: readonly string[]): Promise<Record<OrgBudgetPersonStore, Rows>> {
    const out = Object.fromEntries(ORG_BUDGET_PERSON_STORES.map((store) => [store, []])) as unknown as Record<OrgBudgetPersonStore, Rows>;
    if (hmacs.length === 0) return out;
    const h = list(hmacs);
    out.org_budget_person_links = await this.db.query(`
      SELECT platform, key_version, created_at, updated_at FROM org_budget_person_links WHERE hmac IN (${dialectOf(this.db).jsonEachText()}) ORDER BY created_at
    `, [h]);
    const tiers = await this.personTiers(hmacs);
    const t = list(tiers);
    out.org_budget_people = await this.db.query(`
      SELECT company_id, display_name, verified, created_at, last_used_at FROM org_budget_people
       WHERE 'person:' || id IN (${dialectOf(this.db).jsonEachText()}) ORDER BY created_at
    `, [t]);
    out.org_budget_limits = await this.db.query(`SELECT * FROM org_budget_limits WHERE tier_key IN (${dialectOf(this.db).jsonEachText()})`, [t]);
    out.org_budget_usage = await this.db.query(`
      SELECT period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns FROM org_budget_usage
       WHERE tier_key IN (${dialectOf(this.db).jsonEachText()}) ORDER BY period_kind, period_key
    `, [t]);
    out.org_budget_reservations = await this.db.query(`
      SELECT created_at, expires_at, vendor, model, micro_usd, turns FROM org_budget_reservations
       WHERE requester_hmac IN (${dialectOf(this.db).jsonEachText()}) OR subject_tier IN (${dialectOf(this.db).jsonEachText()}) ORDER BY created_at
    `, [h, t]);
    out.org_budget_ledger = await this.db.query(`
      SELECT at, vendor, model, micro_usd, turns, estimated FROM org_budget_ledger
       WHERE requester_hmac IN (${dialectOf(this.db).jsonEachText()}) OR subject_tier IN (${dialectOf(this.db).jsonEachText()}) ORDER BY at
    `, [h, t]);
    out.org_budget_refusals = await this.db.query(`
      SELECT reason, stage, count, first_at, last_at FROM org_budget_refusals WHERE requester_hmac IN (${dialectOf(this.db).jsonEachText()}) ORDER BY first_at
    `, [h]);
    out.org_budget_admin_log = tiers.length === 0 ? [] : await this.db.query(`
      SELECT action, at FROM org_budget_admin_log
       WHERE EXISTS (SELECT 1 FROM (${dialectOf(this.db).jsonEachText()}) AS each_tier
         WHERE (',' || target || ',') LIKE ('%,' || each_tier.value || ',%')) ORDER BY at
    `, [t]);
    return out;
  }

  async eraseByHmacs(hmacs: readonly string[]): Promise<Record<OrgBudgetPersonStore, number>> {
    const counts = Object.fromEntries(ORG_BUDGET_PERSON_STORES.map((store) => [store, 0])) as Record<OrgBudgetPersonStore, number>;
    if (hmacs.length === 0) return counts;
    const h = list(hmacs);
    const personIds = await this.personIds(hmacs);
    counts.org_budget_person_links = await this.run(`DELETE FROM org_budget_person_links WHERE hmac IN (${dialectOf(this.db).jsonEachText()})`, [h]);
    const removedTiers: string[] = [];
    for (const personId of personIds) {
      const remaining = (await queryOne<{ n: number }>(this.db, `SELECT COUNT(*) AS n FROM org_budget_person_links WHERE person_id = ?`, [personId]))?.n ?? 0;
      if (remaining === 0) {
        counts.org_budget_people += await this.run(`DELETE FROM org_budget_people WHERE id = ?`, [personId]);
        removedTiers.push(`person:${personId}`);
      } else {
        counts.org_budget_people += await this.run(`UPDATE org_budget_people SET display_name = '' WHERE id = ?`, [personId]);
      }
    }
    const t = list(removedTiers);
    counts.org_budget_limits = await this.run(`DELETE FROM org_budget_limits WHERE tier_key IN (${dialectOf(this.db).jsonEachText()})`, [t]);
    counts.org_budget_usage = await this.run(`DELETE FROM org_budget_usage WHERE tier_key IN (${dialectOf(this.db).jsonEachText()})`, [t]);
    for (const table of ["org_budget_reservations", "org_budget_ledger"] as const) {
      counts[table] = await this.run(`
        UPDATE ${table} SET
          requester_hmac = CASE WHEN requester_hmac IN (${dialectOf(this.db).jsonEachText()}) THEN ? ELSE requester_hmac END,
          requester_key_version = CASE WHEN requester_hmac IN (${dialectOf(this.db).jsonEachText()}) THEN NULL ELSE requester_key_version END,
          subject_tier = CASE WHEN subject_tier IN (${dialectOf(this.db).jsonEachText()}) THEN ? ELSE subject_tier END
        WHERE requester_hmac IN (${dialectOf(this.db).jsonEachText()}) OR subject_tier IN (${dialectOf(this.db).jsonEachText()})
      `, argsOf({ h, t, redacted: REDACTED_REQUESTER, subject: REDACTED_SUBJECT_TIER }, "h", "redacted", "h", "t", "subject", "h", "t"));
    }
    counts.org_budget_refusals = await this.run(`
      UPDATE org_budget_refusals SET
        requester_hmac = CASE WHEN requester_hmac IN (${dialectOf(this.db).jsonEachText()}) THEN ? || ':' || id ELSE requester_hmac END,
        tier_key = CASE WHEN tier_key IN (${dialectOf(this.db).jsonEachText()}) THEN ? ELSE tier_key END
      WHERE requester_hmac IN (${dialectOf(this.db).jsonEachText()}) OR tier_key IN (${dialectOf(this.db).jsonEachText()})
    `, argsOf({ h, t, redacted: REDACTED_REQUESTER }, "h", "redacted", "t", "redacted", "h", "t"));
    for (const tier of removedTiers) {
      // 対象は `person:<id>` か、 まとめ・分けの `person:<a>,person:<b>`。 その人の印だけを置き換える。
      counts.org_budget_admin_log += await this.run(`
        UPDATE org_budget_admin_log SET target = trim(replace(',' || target || ',', ',' || ? || ',', ',' || ? || ','), ',')
         WHERE (',' || target || ',') LIKE ('%,' || ? || ',%')
      `, argsOf({ tier, redacted: REDACTED_REQUESTER }, "tier", "redacted", "tier"));
    }
    return counts;
  }

  private async personIds(hmacs: readonly string[]): Promise<string[]> {
    return (await this.db.query<{ person_id: string }>(
      `SELECT DISTINCT person_id FROM org_budget_person_links WHERE hmac IN (${dialectOf(this.db).jsonEachText()}) ORDER BY person_id`, [list(hmacs)],
    )).map((row) => row.person_id);
  }

  private async personTiers(hmacs: readonly string[]): Promise<string[]> {
    return (await this.personIds(hmacs)).map((id) => `person:${id}`);
  }

  private async run(sql: string, args: DbParams): Promise<number> {
    return (await this.db.exec(sql, args)).changes;
  }
}
