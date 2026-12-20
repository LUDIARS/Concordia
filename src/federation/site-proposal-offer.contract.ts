const FORBIDDEN_KEYS = new Set([
  "ticket_id",
  "owner_ticket",
  "owner_ticket_id",
  "ticket",
  "launch_origin",
  "cwd",
  "approved",
  "auto_launch",
  "launch",
]);

export default {
  post(result: Record<string, unknown>): boolean {
    if (!result || typeof result !== "object") return false;
    if (result.type !== "proposal-offer") return false;
    if (typeof result.hq_proposal_id !== "string" || !result.hq_proposal_id.trim()) return false;
    for (const key of Object.keys(result)) {
      if (FORBIDDEN_KEYS.has(key)) return false;
    }
    return true;
  },
};
