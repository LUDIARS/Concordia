const PROPOSAL_SOURCES = new Set(["owner-task", "kaizen-proposal", "agent-proposal"]);

export default {
  post(
    result: ReadonlyArray<{ id: string; source_kind: string }>,
    openCards: ReadonlyArray<{ id: string; source_kind: string }>,
  ): boolean {
    if (!Array.isArray(result)) return false;
    if (result.some((card) => PROPOSAL_SOURCES.has(card.source_kind))) return false;
    const expected = openCards.filter((card) => !PROPOSAL_SOURCES.has(card.source_kind));
    return result.length === expected.length && result.every((card, index) => card.id === expected[index]!.id);
  },
};
