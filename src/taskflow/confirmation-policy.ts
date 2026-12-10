import { isHumanConfirmation } from "./human-confirmation.js";
import type { TriageTarget, TriageTask } from "./triage-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:5e21d5aa */
import augurContract_420af841 from './confirmation-policy.contract.js'; /* augur-inject:contract-predicate:6398b216 */
import augurContract_f96a7b94 from './confirmation-readback.contract.js'; /* augur-inject:contract-predicate:6ee25566 */

export type ConfirmationChoice =
  | { action: "confirmed"; note: "" }
  | { action: "problem"; note: string };

export type ConfirmationDecision = ConfirmationChoice & { id: string; actor: string; at: number };
export type ConfirmationPatch = { status: "done" | "open"; description: string };
export type ConfirmationOutcome = "done" | "problem" | "changed" | "unknown";

export function confirmationPatch(task: TriageTask | null, target: TriageTarget,
  decision: ConfirmationDecision): ConfirmationPatch | null {
  if (!task || task.id !== target.id || task.revision !== target.revision || task.status !== "open"
    || task.working || !isHumanConfirmation(task.title)) return null;
  const label = decision.action === "confirmed" ? "確認済み" : "問題あり";
  const marker = `Concordia 確認 ${decision.id} / ${new Date(decision.at).toISOString()} / ${decision.actor} / ${label}`;
  return {
    status: decision.action === "confirmed" ? "done" : "open",
    description: [task.body, marker, decision.note].filter(Boolean).join("\n\n"),
  };
}
// @ts-expect-error augur-inject
confirmationPatch = contract(confirmationPatch, { ...augurContract_420af841, contractId: 'actio-checksheet-C-1975', mode: 'observe', sample: 1, where: 'src/taskflow/confirmation-policy.ts:12', rule: 'contract-wrap', id: '420af841' }); /* augur-inject:contract-wrap:420af841 */

export function confirmationReadback(task: TriageTask | null, patch: ConfirmationPatch): boolean {
  return task !== null && task.status === patch.status && task.body === patch.description;
}
// @ts-expect-error augur-inject
confirmationReadback = contract(confirmationReadback, { ...augurContract_f96a7b94, contractId: 'actio-checksheet-C-1976', mode: 'observe', sample: 1, where: 'src/taskflow/confirmation-policy.ts:24', rule: 'contract-wrap', id: 'f96a7b94' }); /* augur-inject:contract-wrap:f96a7b94 */
