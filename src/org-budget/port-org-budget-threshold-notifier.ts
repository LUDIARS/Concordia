/**
 * 会社・組織の段が上限の 80%・100% に達したら、 持ち主へ 1 回だけ知らせる (spec §6.4)。 非同期の DB の口 (spec/design/db-port.md) の上の adapter。
 *
 * - 見るのは精算済みの額だけ (予約中は最大の見積もりなので、 数えると早く知らせすぎる)。 日と月のそれぞれで見る。
 * - 段・期間・しきい値ごとに org_budget_notices へ印を付け、 印を付けられたときだけ知らせる (本体と chat-worker が
 *   同じ DB を見回っても、 重ねて知らせない)。 同時に 2 つのしきい値を越えたら、 大きい方だけを知らせる。
 * - 文に金額・割合・人の名前を出さない (CC-OKB-INV-08、 J4)。 会社名と「今日／今月」だけを入れる。 宛先 (持ち主の DM) は送る側が決める。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.4
 */
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { OrgBudgetNoticesRepo, type NoticeKey } from "../db/org-budget-notices-repo.js";
import { OrgBudgetUsageRepo } from "../db/org-budget-usage-repo.js";
import type { DbPort } from "../db/port/types.js";
import type { BudgetLimit } from "./budget-amount.js";
import { ORG_BUDGET_DEFAULTS } from "./budget-defaults.js";
import { budgetPeriodKeys } from "./budget-period.js";
import { ownerBudgetNoticeText, reachedThresholds } from "./budget-thresholds.js";
import { budgetTierKey, ORG_BUDGET_VENDORS, type OrgBudgetVendor } from "./budget-tier.js";

export interface OrgBudgetOwnerNotice {
  tierKey: string;
  periodKind: "day" | "month";
  periodKey: string;
  threshold: number;
  /** 持ち主へ送る文 (数値を持たない)。 */
  text: string;
}

export interface OrgBudgetThresholdNotifierDeps {
  db: DbPort;
  /** 会社 ID から表示の名前 (本社は「本社」)。 */
  companyName: (companyId: string) => Promise<string>;
  send: (notice: OrgBudgetOwnerNotice) => void | Promise<void>;
  thresholds?: readonly number[];
}

const VENDOR_NAME: Record<OrgBudgetVendor, string> = { anthropic: "Anthropic", openai: "OpenAI" };
const PERIOD_NAME = { day: "今日", month: "今月" } as const;

interface WatchedTier {
  tierKey: string;
  name: string;
  day: BudgetLimit;
  month: BudgetLimit;
}

export class PortOrgBudgetThresholdNotifier {
  private readonly thresholds: readonly number[];

  constructor(private readonly deps: OrgBudgetThresholdNotifierDeps) {
    this.thresholds = deps.thresholds ?? ORG_BUDGET_DEFAULTS.noticeThresholds;
  }

  /** 見る段 (会社の名前は子会社の repo から読むので、 トランザクションの前に引く)。 */
  private async watched(config: OrgBudgetConfigRepo): Promise<WatchedTier[]> {
    const tiers: WatchedTier[] = [];
    for (const vendor of ORG_BUDGET_VENDORS) {
      const org = await config.getOrg(vendor);
      if (org) tiers.push({ tierKey: budgetTierKey({ kind: "org", vendor }), name: `組織 (${VENDOR_NAME[vendor]})`, day: org.day, month: org.month });
    }
    for (const company of await config.listCompanies()) {
      tiers.push({ tierKey: budgetTierKey({ kind: "company", companyId: company.companyId }), name: await this.deps.companyName(company.companyId), day: company.day, month: company.month });
    }
    return tiers;
  }

  /** 新しく達したしきい値に印を付ける (1 つの書き込みのトランザクション)。 知らせるものを返す。 */
  private async markDue(nowMs: number): Promise<OrgBudgetOwnerNotice[]> {
    const tiers = await this.watched(new OrgBudgetConfigRepo(this.deps.db));
    return this.deps.db.transaction(async (tx): Promise<OrgBudgetOwnerNotice[]> => {
      const usage = new OrgBudgetUsageRepo(tx);
      const notices = new OrgBudgetNoticesRepo(tx);
      const keys = budgetPeriodKeys(nowMs);
      const due: OrgBudgetOwnerNotice[] = [];
      for (const tier of tiers) {
        for (const periodKind of ["day", "month"] as const) {
          const key: NoticeKey = { tierKey: tier.tierKey, periodKind, periodKey: keys[periodKind] };
          const reached = reachedThresholds({
            limitMicroUsd: tier[periodKind].microUsd,
            afterMicroUsd: (await usage.get(key)).settled.microUsd,
            thresholds: this.thresholds,
            alreadyNotified: await notices.notified(key),
          });
          const marked: number[] = [];
          for (const threshold of reached) if (await notices.mark(key, threshold, nowMs)) marked.push(threshold);
          const threshold = marked.at(-1);
          if (threshold === undefined) continue;
          due.push({ ...key, threshold, text: ownerBudgetNoticeText({ scopeName: `${tier.name} (${PERIOD_NAME[periodKind]})`, threshold }) });
        }
      }
      return due;
    }, { mode: "write" });
  }

  /** 見回り (定期の処理・精算の後から呼ぶ)。 知らせた数を返す。 */
  async check(nowMs: number): Promise<number> {
    const due = await this.markDue(nowMs);
    for (const notice of due) await this.deps.send(notice);
    return due.length;
  }
}
