export default {
  post(result: unknown, priority: unknown, inspection: unknown, approved: unknown): boolean {
    if (!inspection || typeof inspection !== "object" || !("kind" in inspection)) return false;
    if (inspection.kind === "unclear" || inspection.kind === "implemented") return result === inspection.kind;
    if (!("heavy" in inspection)) return false;
    const urgent = priority === "critical" || priority === "urgent" || priority === "high";
    return result === (inspection.heavy && !urgent && approved !== true ? "approval" : "dispatch");
  },
};
