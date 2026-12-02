import type { Candidate } from "./policy.js";

/** CC-AL-INV-11: slots reserved by the auto-loop while stampede mode is ON. */
export const STAMPEDE_LIMIT = 5;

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
  return candidates.filter(task => task.status === "pending" && !task.assigned)
    .sort((a, b) => createdTime(b) - createdTime(a) || a.reference.localeCompare(b.reference));
}
