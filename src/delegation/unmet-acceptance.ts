import type { ReportedAcceptanceItem } from "./acceptance-reconcile.js";
import type { AugurAcceptanceItem } from "./augur-acceptance.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:d4900665 */
import augurContract_547272d4 from './unmet-acceptance-c-971.contract.js'; /* augur-inject:contract-predicate:b3a6e78f */

/** CC-TF-VERIFY-01: Only a trusted aggregate can establish an observed violation. */
export function planUnmetAcceptance(
  reported: readonly ReportedAcceptanceItem[],
  observed: readonly AugurAcceptanceItem[],
): { work: ReportedAcceptanceItem[]; waiting: ReportedAcceptanceItem[] } {
  const violations = new Set(observed.filter(item => !item.met
    && /^violated: calls \d+, observed \d+, violations [1-9]\d* \[/.test(item.note ?? ""))
    .map(item => item.criterion));
  const work: ReportedAcceptanceItem[] = [];
  const waiting: ReportedAcceptanceItem[] = [];
  for (const item of reported) {
    if (!item.met) (violations.has(item.criterion) ? work : waiting).push(item);
  }
  return { work, waiting };
}
// @ts-expect-error augur-inject
planUnmetAcceptance = contract(planUnmetAcceptance, { ...augurContract_547272d4, contractId: 'actio-triage-C-971', mode: 'observe', sample: 1, where: 'src/delegation/unmet-acceptance.ts:5', rule: 'contract-wrap', id: '547272d4' }); /* augur-inject:contract-wrap:547272d4 */
