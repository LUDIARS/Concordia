export default {
  post(
    result: { nextState: string; error: string | null },
    launchResult: { ok: boolean; error?: string },
  ): boolean {
    if (launchResult.ok) {
      return result.nextState === "launched" && result.error === null;
    }
    return result.nextState === "launch_failed"
      && typeof result.error === "string"
      && result.error.trim().length > 0;
  },
};
