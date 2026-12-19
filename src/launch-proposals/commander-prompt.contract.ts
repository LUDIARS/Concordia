export default {
  post(
    result: string,
    input: { stages: readonly string[]; title: string; body: string; note?: string | null },
  ): boolean {
    if (typeof result !== "string" || result.length === 0) return false;
    const stages = new Set(input.stages);
    if (!result.includes(input.title.trim()) || !result.includes(input.body.trim())) return false;
    if (input.note && input.note.trim() && !result.includes(input.note.trim())) return false;
    if (!stages.has("design") && !result.includes("設計") && !result.includes("やらない")) return false;
    if (!stages.has("implement") && !result.includes("やらない")) return false;
    if (!stages.has("refute") && !result.includes("やらない")) return false;
    if (stages.has("refute")) {
      if (!result.includes("別") || !result.includes("2 回") || !result.includes("dots") || !result.includes("Astra")) {
        return false;
      }
    }
    return true;
  },
  postThrow(error: unknown): boolean {
    return (error as { code?: unknown } | null)?.code === "invalid_launch_proposal_input";
  },
};
