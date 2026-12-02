export default {
  post(result: unknown, inspection: unknown): boolean {
    if (!inspection || typeof inspection !== "object" || !("kind" in inspection)) return false;
    if (inspection.kind === "unclear" || inspection.kind === "implemented") return result === inspection.kind;
    return inspection.kind === "ready" && result === "dispatch";
  },
};
