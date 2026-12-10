import type { Candidate } from "./policy.js";
import { isHumanConfirmation } from "../taskflow/human-confirmation.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:2e3de73a */
import augurContract_ff3c4bb6 from './stampede-preflight.contract.js'; /* augur-inject:contract-predicate:487abc3f */

/** CC-AL-INV-11: slots reserved by the auto-loop while stampede mode is ON. */
export const STAMPEDE_LIMIT = 5;
export const STAMPEDE_QUESTION_LIMIT = 5;

/** The caller supplies only unchecked candidates, in stampede order. */
export function stampedePreflight(candidates: readonly Candidate[]): readonly Candidate[] {
  return candidates.slice(0, 5);
}
// @ts-expect-error augur-inject
stampedePreflight = contract(stampedePreflight, { ...augurContract_ff3c4bb6, contractId: 'stampede-C-901', mode: 'observe', sample: 1, where: 'src/auto-loop/stampede-policy.ts:8', rule: 'contract-wrap', id: 'ff3c4bb6' }); /* augur-inject:contract-wrap:ff3c4bb6 */

/** Stampede replaces the configured auto-loop limit; the delegation queue limit still applies. */
export function autoLoopLimit(stampede: boolean, configured: number): number {
  return stampede ? STAMPEDE_LIMIT : configured;
}

function createdTime(task: Candidate): number {
  const time = Date.parse(task.createdAt);
  return Number.isFinite(time) ? time : -Infinity;
}

/**
 * CC-AL-INV-11: every pending, unassigned task of the linked projects, newest Actio creation first.
 * Tasks without a readable creation time go last; ties fall back to the reference.
 */
export function orderStampedeCandidates(candidates: readonly Candidate[]): Candidate[] {
  return candidates.filter(task => task.status === "pending" && !task.assigned && !isHumanConfirmation(task.title))
    .sort((a, b) => createdTime(b) - createdTime(a) || a.reference.localeCompare(b.reference));
}
