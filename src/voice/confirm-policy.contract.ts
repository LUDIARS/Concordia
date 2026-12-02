export default {
  post(result: string, phase: string, now: number, confirmAt: number): boolean {
    if (phase === "cancelled") return result === "cancelled";
    if (phase === "unknown" || phase === "submitting") return result === "reconcile";
    if (phase === "submitted") return result === "submitted";
    return result === (now < confirmAt ? "early" : "submit");
  },
};
