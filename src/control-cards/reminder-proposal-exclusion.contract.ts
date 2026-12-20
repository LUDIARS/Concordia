const PROPOSAL_SOURCES = new Set(["owner-task", "kaizen-proposal", "agent-proposal"]);

export default {
  post(
    result: { kind: "send" } | { kind: "skip"; reason: string },
    input: {
      card: { state: string; remind_at: number | null; source_kind: string };
      lastSentAt: number | null;
      nowMs: number;
      quiet: boolean;
    },
  ): boolean {
    if (input.card.state !== "open") {
      return result.kind === "skip" && result.reason === "closed";
    }
    if (PROPOSAL_SOURCES.has(input.card.source_kind)) {
      return result.kind === "skip" && result.reason === "proposal_card";
    }
    return true;
  },
};
