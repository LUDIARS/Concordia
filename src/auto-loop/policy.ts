import { DEFAULT_DAY_BOUNDARY } from "../daily-goal-run/business-day.js";
import { isAutoLoopTarget } from "./scope-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:a2b1031c */
import augurContract_f0bdeebe from './candidate-order.contract.js'; /* augur-inject:contract-predicate:596d2cc6 */
import augurContract_9aae82b6 from './admission.contract.js'; /* augur-inject:contract-predicate:80820b22 */
import augurContract_eab0a557 from './gate.contract.js'; /* augur-inject:contract-predicate:97919048 */
import augurContract_8b09493b from './business-date.contract.js'; /* augur-inject:contract-predicate:f60f1269 */

export const DEFAULT_AUTO_LOOP_LIMIT = 3;
export const AUTO_LOOP_REPORT_TIME = DEFAULT_DAY_BOUNDARY;

export interface Candidate {
  project: string;
  reference: string;
  title: string;
  repoPath: string;
  status: string;
  priority: string | null;
  createdAt: string;
  category?: string | null;
  assigned?: boolean;
}

export type Inspection =
  | { kind: "ready"; heavy: boolean; reason: string }
  | { kind: "unclear"; question: string }
  | { kind: "implemented"; evidence: readonly string[] };

function priorityRank(priority: string | null): number {
  if (priority === "high" || priority === "urgent" || priority === "critical") return 0;
  if (priority === "medium") return 1;
  return priority === "low" ? 2 : 3;
}

export function orderCandidates(candidates: readonly Candidate[], enabled: ReadonlySet<string>,
  categories: ReadonlySet<string> = new Set()): Candidate[] {
  return candidates.filter((task) => task.status === "pending" && isAutoLoopTarget(task, enabled, categories))
    .sort((a, b) => priorityRank(a.priority) - priorityRank(b.priority)
      || Date.parse(a.createdAt) - Date.parse(b.createdAt) || a.reference.localeCompare(b.reference));
}
// @ts-expect-error augur-inject
orderCandidates = contract(orderCandidates, { ...augurContract_f0bdeebe, contractId: 'auto-loop-C-1', mode: 'observe', sample: 1, where: 'src/auto-loop/policy.ts:26', rule: 'contract-wrap', id: 'f0bdeebe' }); /* augur-inject:contract-wrap:f0bdeebe */

export function canReserve(limit: number, reserved: number, globalLimit: number, globalUsed: number): boolean {
  return reserved < limit && (globalLimit === 0 || globalUsed < globalLimit);
}
// @ts-expect-error augur-inject
canReserve = contract(canReserve, { ...augurContract_9aae82b6, contractId: 'auto-loop-C-2', mode: 'observe', sample: 1, where: 'src/auto-loop/policy.ts:32', rule: 'contract-wrap', id: '9aae82b6' }); /* augur-inject:contract-wrap:9aae82b6 */

export function inspectionAction(priority: string | null, inspection: Inspection, approved: boolean):
  "unclear" | "implemented" | "approval" | "dispatch" {
  if (inspection.kind !== "ready") return inspection.kind;
  return inspection.heavy && priorityRank(priority) > 0 && !approved ? "approval" : "dispatch";
}
// @ts-expect-error augur-inject
inspectionAction = contract(inspectionAction, { ...augurContract_eab0a557, contractId: 'auto-loop-C-3', mode: 'observe', sample: 1, where: 'src/auto-loop/policy.ts:36', rule: 'contract-wrap', id: 'eab0a557' }); /* augur-inject:contract-wrap:eab0a557 */

const JST_OFFSET_HOURS = 9;
const HOUR_MS = 60 * 60 * 1000;
const DAY_BOUNDARY_HOUR = Number(DEFAULT_DAY_BOUNDARY.split(":")[0]);

export function autoLoopBusinessDate(now: number): string {
  return new Date(now + (JST_OFFSET_HOURS - DAY_BOUNDARY_HOUR) * HOUR_MS).toISOString().slice(0, 10);
}
// @ts-expect-error augur-inject
autoLoopBusinessDate = contract(autoLoopBusinessDate, { ...augurContract_8b09493b, contractId: 'auto-loop-C-4', mode: 'observe', sample: 1, where: 'src/auto-loop/policy.ts:46', rule: 'contract-wrap', id: '8b09493b' }); /* augur-inject:contract-wrap:8b09493b */
