import type { MemberResult } from "./assign.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:61f97ed8 */
import augurContract_ac5b3987 from './tag-assignment-summary.contract.js'; /* augur-inject:contract-predicate:6cc3bd3a */

type TagAssignmentStatus = "added" | "already_has" | "ambiguous" | "failed";

export interface TagAssignmentSummary {
  dry_run: boolean;
  counts: Record<TagAssignmentStatus | "matched", number>;
  results: { discord_user_id: string; status: TagAssignmentStatus }[];
}

export function summarizeTagAssignment(
  dryRun: boolean, assignments: readonly MemberResult[], ambiguous: readonly string[],
): TagAssignmentSummary {
  const counts = { matched: assignments.length, added: 0, already_has: 0, ambiguous: ambiguous.length, failed: 0 };
  const results = assignments.map(({ discord_user_id, status }) => {
    const outcome: TagAssignmentStatus = status === "added" || status === "already_has" ? status : "failed";
    counts[outcome]++;
    return { discord_user_id, status: outcome };
  });
  return {
    dry_run: dryRun,
    counts,
    results: [...results, ...ambiguous.map(discord_user_id => ({ discord_user_id, status: "ambiguous" as const }))],
  };
}
// @ts-expect-error augur-inject
summarizeTagAssignment = contract(summarizeTagAssignment, { ...augurContract_ac5b3987, contractId: 'team-roles-C-625', mode: 'observe', sample: 1, where: 'src/team-role-assignments/tag-assignment-summary.ts:11', rule: 'contract-wrap', id: 'ac5b3987' }); /* augur-inject:contract-wrap:ac5b3987 */
