const VALID_STAGES = new Set(["design", "implement", "refute"]);

export default {
  post(
    result:
      | {
          ok: true;
          value: {
            requestId: string;
            sourceKey: string;
            project: string;
            title: string;
            text: string;
            stages: readonly string[];
            commander: string;
            target: string;
            issuedBy: string;
          };
        }
      | { ok: false; error: string },
  ): boolean {
    if (!result || typeof result.ok !== "boolean") return false;
    if (!result.ok) {
      return typeof result.error === "string" && result.error.length > 0;
    }
    const v = result.value;
    if (!v.requestId.trim() || !v.project.trim() || !v.title.trim() || !v.text.trim() || !v.issuedBy.trim()) {
      return false;
    }
    if (v.sourceKey !== `remote-owner-entry:instruction:${v.requestId}`) return false;
    if (!Array.isArray(v.stages) || v.stages.length === 0) return false;
    if (!v.stages.every((s) => VALID_STAGES.has(s))) return false;
    if (v.commander !== "claude" && v.commander !== "neon") return false;
    if (v.target !== "hq-pc" && !/^site:[a-z0-9][a-z0-9-]{1,63}$/.test(v.target)) return false;
    return true;
  },
};
