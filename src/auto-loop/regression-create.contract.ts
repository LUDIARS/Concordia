interface Merge {
  status: string;
  mergedAt: number;
  regressionJob: boolean;
}

export default {
  post(result: unknown, merge: Merge, day: string): boolean {
    const start = Date.parse(`${day}T04:00:00+09:00`);
    const withinDay = merge.mergedAt >= start && merge.mergedAt < start + 86_400_000;
    return result === (withinDay && merge.status === "merged" && !merge.regressionJob);
  },
};
