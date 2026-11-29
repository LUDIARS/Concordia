type Result = { discord_user_id: string; status: string };

export default {
  post(
    outcome: { dry_run: boolean; results: Result[]; counts: Record<string, number> },
    dryRun: boolean,
    results: readonly Result[],
    ambiguous: readonly string[],
  ): boolean {
    const expected = [
      ...results.map(({ discord_user_id, status }) => ({
        discord_user_id, status: status === "added" || status === "already_has" ? status : "failed",
      })),
      ...ambiguous.map(discord_user_id => ({ discord_user_id, status: "ambiguous" })),
    ];
    return outcome.dry_run === dryRun &&
      outcome.results.length === expected.length &&
      outcome.results.every((item, index) => Object.keys(item).length === 2 &&
        item.discord_user_id === expected[index].discord_user_id && item.status === expected[index].status) &&
      outcome.counts.matched === results.length &&
      ["added", "already_has", "failed", "ambiguous"].every(status =>
        outcome.counts[status] === expected.filter(item => item.status === status).length);
  },
};
