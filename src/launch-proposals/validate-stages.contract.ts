const ALLOWED = new Set(["design", "implement", "refute"]);
const ORDER = ["design", "implement", "refute"];

export default {
  post(result: readonly string[], raw: unknown): boolean {
    if (!Array.isArray(result) || result.length === 0) return false;
    if (!Array.isArray(raw) || raw.length === 0) return false;
    if (raw.some((item) => typeof item !== "string" || !ALLOWED.has(item))) return false;
    const expected = ORDER.filter((stage) => raw.includes(stage));
    return result.length === expected.length && result.every((stage, idx) => stage === expected[idx]);
  },
  postThrow(error: unknown, raw: unknown): boolean {
    const code = (error as { code?: unknown } | null)?.code;
    if (code !== "invalid_launch_proposal_input") return false;
    return !Array.isArray(raw) || raw.length === 0 || raw.some((item) => typeof item !== "string" || !ALLOWED.has(item));
  },
};
