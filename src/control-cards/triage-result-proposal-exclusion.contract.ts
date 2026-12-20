export default {
  post(
    result: { apply: ReadonlyArray<{ cardId: string }>; dropped: ReadonlyArray<{ card_id: string | null }> },
    _detail: unknown,
    openCardIds: ReadonlySet<string>,
    _nowMs: number,
    excludedCardIds?: ReadonlySet<string>,
  ): boolean {
    if (!result || !Array.isArray(result.apply)) return false;
    for (const item of result.apply) {
      if (!openCardIds.has(item.cardId)) return false;
      if (excludedCardIds?.has(item.cardId)) return false;
    }
    return true;
  },
};
