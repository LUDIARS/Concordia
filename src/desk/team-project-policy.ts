import { teamRepositoryKey, type TeamDeskProject } from "./team-repository-key.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:671fcb16 */
import augurContract_ffe5b04c from './team-project-policy.contract.js'; /* augur-inject:contract-predicate:a01bd7b1 */

export { teamRepositoryKey, type TeamDeskProject };

export function resolveTeamDeskProject(
  teamRepositories: readonly string[],
  projects: readonly TeamDeskProject[],
): TeamDeskProject | null {
  const owned = new Set(teamRepositories.map(teamRepositoryKey).filter(key => key !== null));
  const matches = projects.filter(project => {
    const key = teamRepositoryKey(project.repoOrigin ?? "");
    return key !== null && owned.has(key);
  });
  return matches.length === 1 ? matches[0]! : null;
}
// @ts-expect-error augur-inject
resolveTeamDeskProject = contract(resolveTeamDeskProject, { ...augurContract_ffe5b04c, contractId: 'team-project-desk-C-1', mode: 'observe', sample: 1, where: 'src/desk/team-project-policy.ts:15', rule: 'contract-wrap', id: 'ffe5b04c' }); /* augur-inject:contract-wrap:ffe5b04c */
