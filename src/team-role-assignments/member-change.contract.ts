export default {
  post(result: { status: string; mutate: boolean }, action: string, hasRole: boolean, dryRun: boolean): boolean {
    const expected = action === "add"
      ? (hasRole ? "already_has" : "added")
      : (hasRole ? "removed" : "not_has");
    const changesRole = expected === "added" || expected === "removed";
    return result.status === expected && result.mutate === (changesRole && !dryRun);
  },
};
