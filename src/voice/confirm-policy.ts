import { contract } from './ontime-runtime.js'; /* augur-inject:import:6e8d041f */
import augurContract_e2e1a8b6 from './confirm-policy.contract.js'; /* augur-inject:contract-predicate:1ba33d58 */
export type ProposalPhase = "pending" | "cancelled" | "submitting" | "unknown" | "submitted";

export function confirmDecision(phase: ProposalPhase, now: number, confirmAt: number):
  "cancelled" | "reconcile" | "submitted" | "early" | "submit" {
  if (phase === "cancelled") return "cancelled";
  if (phase === "submitting" || phase === "unknown") return "reconcile";
  if (phase === "submitted") return "submitted";
  return now < confirmAt ? "early" : "submit";
}
// @ts-expect-error augur-inject
confirmDecision = contract(confirmDecision, { ...augurContract_e2e1a8b6, contractId: 'voice-buddy-C-802', mode: 'observe', sample: 1, where: 'src/voice/confirm-policy.ts:3', rule: 'contract-wrap', id: 'e2e1a8b6' }); /* augur-inject:contract-wrap:e2e1a8b6 */

export function isCancellation(text: string): boolean {
  return /^(?:やめて(?:ください)?|キャンセル(?:して(?:ください)?)?|違う|ちがう|取り消して(?:ください)?|中止(?:して(?:ください)?)?)[\s\p{P}]*$/u
    .test(text.normalize("NFKC").replace(/[\s\p{P}]+/gu, ""));
}
