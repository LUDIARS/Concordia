import { teamRepositoryKey, type TeamDeskProject } from "./team-project-policy.js";

export default {
  post(result: TeamDeskProject | null, teamRepositories: readonly string[], projects: readonly TeamDeskProject[]): boolean {
    const sourceKeys = teamRepositories.map(teamRepositoryKey);
    const matches = projects.filter(project => {
      const key = teamRepositoryKey(project.repoOrigin ?? "");
      return key !== null && sourceKeys.includes(key);
    });
    return matches.length === 1 ? result === matches[0] : result === null;
  },
};
