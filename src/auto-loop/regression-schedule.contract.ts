interface Schedule {
  expiresOn: string;
  lastDay: string | null;
  lastResult: string | null;
  runs: number;
  maxRuns: number;
}

export default {
  post(result: unknown, state: Schedule, day: string): boolean {
    const withinLimits = day < state.expiresOn && state.runs < state.maxRuns;
    if (withinLimits) return result === (state.lastDay === day ? "wait" : "run");
    return result === (state.lastResult === "passed" ? "remove" : "hold");
  },
};
