export default {
  post(result: unknown, now: number, progressAt: number, blocker: { reason: string; since: number } | null): boolean {
    return result === (blocker && Number.isFinite(progressAt) && Number.isFinite(blocker.since)
      && now - Math.max(progressAt, blocker.since) >= 1_800_000 ? blocker.reason : null);
  },
};
