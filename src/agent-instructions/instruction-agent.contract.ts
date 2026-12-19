const ALLOWED = new Set(["dots", "duet", "muse", "grok", "gemini"]);

export default {
  post(result: boolean, value: unknown): boolean {
    return result === (typeof value === "string" && ALLOWED.has(value));
  },
};
