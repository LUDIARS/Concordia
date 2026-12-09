/**
 * 「Cc 自身」の枠 (と本社・組織の段) で、 いま組織キーの起動を始められるかを見る (起動前の判定、 予約はしない)。
 *
 * オートループのように Cc 自身の推論で動く巡回は、 組織キーで動かすとき「Cc 自身」の枠と本社の段に入る (spec §2・§6.1)。
 * 画面で「予算で止まっている」ことを出すために、 停止スイッチ・必須の上限・各段の今日と今月を、 相談の起動前と同じ純関数
 * (decideLaunch) で判定する。 依頼者・同時セッションは持たない (Cc 自身は人の段を使わない、 CC-OKB-INV-11)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1・§12 (D9)
 */
import { decideLaunch, type BudgetVerdict } from "./budget-admission.js";
import type { OrgBudgetStore } from "./org-budget-store.js";
import type { OrgBudgetVendor } from "./budget-tier.js";

export async function selfLaunchVerdict(
  store: Pick<OrgBudgetStore, "usageSnapshot">,
  input: { nowMs: number; vendor: OrgBudgetVendor },
): Promise<BudgetVerdict> {
  const snapshot = await store.usageSnapshot({ nowMs: input.nowMs, vendor: input.vendor, subject: { kind: "self" }, sessionId: null });
  return decideLaunch({
    stopped: snapshot.stopped,
    blockedRequester: false,
    newRequester: null,
    resolution: snapshot.resolution,
    tiers: snapshot.tiers,
    personSessions: null,
    companySessions: null,
  });
}
