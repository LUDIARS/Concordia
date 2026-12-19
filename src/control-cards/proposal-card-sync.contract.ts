export default {
  post(
    plan: { close: ReadonlyArray<{ id: string; reason: string }> },
    input: {
      readings: ReadonlyArray<{ kind: string; readable: boolean; resolvedKeys?: ReadonlySet<string> }>;
      openCards: ReadonlyArray<{ id: string; source_kind: string; source_key: string; session_id: string | null }>;
    },
  ): boolean {
    const kaizenReading = input.readings.find((r) => r.kind === "kaizen-proposal");
    const closedIds = new Set(plan.close.map((c) => c.id));
    for (const card of input.openCards) {
      if (card.source_kind !== "kaizen-proposal" || card.session_id) continue;
      const isResolvedProposal = Boolean(
        kaizenReading?.readable && kaizenReading.resolvedKeys?.has(card.source_key),
      );
      if (!isResolvedProposal && closedIds.has(card.id)) return false;
      if (isResolvedProposal && !closedIds.has(card.id)) return false;
    }
    return true;
  },
};
