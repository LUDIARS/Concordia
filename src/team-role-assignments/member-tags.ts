import { contract } from './ontime-runtime.js'; /* augur-inject:import:317093b3 */
import augurContract_9e1b3113 from './member-tags.contract.js'; /* augur-inject:contract-predicate:ba88186b */
export type MemberTags = Readonly<Record<string, readonly string[]>>;
export interface MemberNames {
  nickname?: string | null;
  globalName?: string | null;
  username: string;
}

function normalizeTag(value: string): string {
  return value.normalize("NFKC").toLowerCase().replace(/[\p{White_Space}\p{Dash_Punctuation}_・·\uFEFF]/gu, "");
}

export function matchMemberTag(
  member: MemberNames, tags: MemberTags, roleName: string,
): "matched" | "ambiguous" | "unmatched" {
  const displayName = normalizeTag(member.nickname ?? member.globalName ?? member.username);
  const matchingRoles = Object.entries(tags).filter(([, markers]) => markers.some(marker => {
    const normalized = normalizeTag(marker);
    return normalized !== "" && displayName.includes(normalized);
  }));
  if (!matchingRoles.some(([role]) => role === roleName)) return "unmatched";
  return matchingRoles.length === 1 ? "matched" : "ambiguous";
}
// @ts-expect-error augur-inject
matchMemberTag = contract(matchMemberTag, { ...augurContract_9e1b3113, contractId: 'team-roles-C-624', mode: 'observe', sample: 1, where: 'src/team-role-assignments/member-tags.ts:12', rule: 'contract-wrap', id: '9e1b3113' }); /* augur-inject:contract-wrap:9e1b3113 */
