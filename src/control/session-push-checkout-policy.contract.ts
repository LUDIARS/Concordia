export default {
  post(result: unknown, scope: unknown, workflow: unknown): boolean {
    switch (scope) {
      case "workspace-root":
      case "outside":
        return result === false;
      case "root-worktree":
        return result === (workflow === "github");
      case "workspace":
        return result === true;
      default:
        return false;
    }
  },
};
