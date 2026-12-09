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
 * 呼び出し側のトランザクションの中で呼ぶ (自分ではトランザクションを張らない)。
 *
 * SRP: 予算の表の人ごとの SQL だけ。 HMAC を作るのは呼び出し側、 応答の組み立ては privacy の API。
 */
import type Database from "better-sqlite3";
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
  constructor(private readonly db: Database.Database) {}

  exportByHmacs(hmacs: readonly string[]): Record<OrgBudgetPersonStore, Rows> {
    const out = Object.fromEntries(ORG_BUDGET_PERSON_STORES.map((store) => [store, []])) as unknown as Record<OrgBudgetPersonStore, Rows>;
    if (hmacs.length === 0) return out;
    const h = list(hmacs);
    out.org_budget_person_links = this.db.prepare(`
      SELECT platform, key_version, created_at, updated_at FROM org_budget_person_links WHERE hmac IN (SELECT value FROM json_each(?)) ORDER BY created_at
    `).all(h) as Rows;
    const tiers = this.personTiers(hmacs);
    const t = list(tiers);
    out.org_budget_people = this.db.prepare(`
      SELECT company_id, display_name, verified, created_at, last_used_at FROM org_budget_people
       WHERE 'person:' || id IN (SELECT value FROM json_each(?)) ORDER BY created_at
    `).all(t) as Rows;
    out.org_budget_limits = this.db.prepare(`SELECT * FROM org_budget_limits WHERE tier_key IN (SELECT value FROM json_each(?))`).all(t) as Rows;
    out.org_budget_usage = this.db.prepare(`
      SELECT period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns FROM org_budget_usage
       WHERE tier_key IN (SELECT value FROM json_each(?)) ORDER BY period_kind, period_key
    `).all(t) as Rows;
    out.org_budget_reservations = this.db.prepare(`
      SELECT created_at, expires_at, vendor, model, micro_usd, turns FROM org_budget_reservations
       WHERE requester_hmac IN (SELECT value FROM json_each(?)) OR subject_tier IN (SELECT value FROM json_each(?)) ORDER BY created_at
    `).all(h, t) as Rows;
    out.org_budget_ledger = this.db.prepare(`
      SELECT at, vendor, model, micro_usd, turns, estimated FROM org_budget_ledger
       WHERE requester_hmac IN (SELECT value FROM json_each(?)) OR subject_tier IN (SELECT value FROM json_each(?)) ORDER BY at
    `).all(h, t) as Rows;
    out.org_budget_refusals = this.db.prepare(`
      SELECT reason, stage, count, first_at, last_at FROM org_budget_refusals WHERE requester_hmac IN (SELECT value FROM json_each(?)) ORDER BY first_at
    `).all(h) as Rows;
    out.org_budget_admin_log = tiers.length === 0 ? [] : this.db.prepare(`
      SELECT action, at FROM org_budget_admin_log
       WHERE EXISTS (SELECT 1 FROM json_each(?) WHERE (',' || target || ',') LIKE ('%,' || value || ',%')) ORDER BY at
    `).all(t) as Rows;
    return out;
  }

  eraseByHmacs(hmacs: readonly string[]): Record<OrgBudgetPersonStore, number> {
    const counts = Object.fromEntries(ORG_BUDGET_PERSON_STORES.map((store) => [store, 0])) as Record<OrgBudgetPersonStore, number>;
    if (hmacs.length === 0) return counts;
    const h = list(hmacs);
    const personIds = this.personIds(hmacs);
    counts.org_budget_person_links = this.run(`DELETE FROM org_budget_person_links WHERE hmac IN (SELECT value FROM json_each(?))`, h);
    const removedTiers: string[] = [];
    for (const personId of personIds) {
      const remaining = (this.db.prepare(`SELECT COUNT(*) AS n FROM org_budget_person_links WHERE person_id = ?`).get(personId) as { n: number }).n;
      if (remaining === 0) {
        counts.org_budget_people += this.run(`DELETE FROM org_budget_people WHERE id = ?`, personId);
        removedTiers.push(`person:${personId}`);
      } else {
        counts.org_budget_people += this.run(`UPDATE org_budget_people SET display_name = '' WHERE id = ?`, personId);
      }
    }
    const t = list(removedTiers);
    counts.org_budget_limits = this.run(`DELETE FROM org_budget_limits WHERE tier_key IN (SELECT value FROM json_each(?))`, t);
    counts.org_budget_usage = this.run(`DELETE FROM org_budget_usage WHERE tier_key IN (SELECT value FROM json_each(?))`, t);
    for (const table of ["org_budget_reservations", "org_budget_ledger"] as const) {
      counts[table] = this.run(`
        UPDATE ${table} SET
          requester_hmac = CASE WHEN requester_hmac IN (SELECT value FROM json_each(@h)) THEN @redacted ELSE requester_hmac END,
          requester_key_version = CASE WHEN requester_hmac IN (SELECT value FROM json_each(@h)) THEN NULL ELSE requester_key_version END,
          subject_tier = CASE WHEN subject_tier IN (SELECT value FROM json_each(@t)) THEN @subject ELSE subject_tier END
        WHERE requester_hmac IN (SELECT value FROM json_each(@h)) OR subject_tier IN (SELECT value FROM json_each(@t))
      `, { h, t, redacted: REDACTED_REQUESTER, subject: REDACTED_SUBJECT_TIER });
    }
    counts.org_budget_refusals = this.run(`
      UPDATE org_budget_refusals SET
        requester_hmac = CASE WHEN requester_hmac IN (SELECT value FROM json_each(@h)) THEN @redacted || ':' || id ELSE requester_hmac END,
        tier_key = CASE WHEN tier_key IN (SELECT value FROM json_each(@t)) THEN @redacted ELSE tier_key END
      WHERE requester_hmac IN (SELECT value FROM json_each(@h)) OR tier_key IN (SELECT value FROM json_each(@t))
    `, { h, t, redacted: REDACTED_REQUESTER });
    for (const tier of removedTiers) {
      // 対象は `person:<id>` か、 まとめ・分けの `person:<a>,person:<b>`。 その人の印だけを置き換える。
      counts.org_budget_admin_log += this.run(`
        UPDATE org_budget_admin_log SET target = trim(replace(',' || target || ',', ',' || @tier || ',', ',' || @redacted || ','), ',')
         WHERE (',' || target || ',') LIKE ('%,' || @tier || ',%')
      `, { tier, redacted: REDACTED_REQUESTER });
    }
    return counts;
  }

  private personIds(hmacs: readonly string[]): string[] {
    return (this.db.prepare(`SELECT DISTINCT person_id FROM org_budget_person_links WHERE hmac IN (SELECT value FROM json_each(?)) ORDER BY person_id`)
      .all(list(hmacs)) as Array<{ person_id: string }>).map((row) => row.person_id);
  }

  private personTiers(hmacs: readonly string[]): string[] {
    return this.personIds(hmacs).map((id) => `person:${id}`);
  }

  private run(sql: string, ...args: unknown[]): number {
    return Number(this.db.prepare(sql).run(...args).changes ?? 0);
  }
}
