const ALLOWED = new Set(["dots", "duet", "muse", "grok", "gemini"]);

export default {
  post(
    result:
      | {
          ok: true;
          value: {
            kind: string;
            requestId: string;
            sourceKey: string;
            title: string;
            body: string;
            issuer: string;
          };
        }
      | { ok: false; error: string },
    raw: unknown,
  ): boolean {
    if (!result || typeof result.ok !== "boolean") return false;
    if (!result.ok) return typeof result.error === "string" && result.error.length > 0;
    const v = result.value;
    if (v.kind !== "agent-request") return false;
    if (!ALLOWED.has(v.issuer)) return false;
    if (!/^agent-request:[a-f0-9]{64}$/.test(v.sourceKey)) return false;
    if (!v.requestId.trim() || !v.title.trim() || !v.body.trim()) return false;
    if (raw && typeof raw === "object" && !Array.isArray(raw)) {
      const obj = raw as Record<string, unknown>;
      if (obj.agent !== undefined && (typeof obj.agent !== "string" || !ALLOWED.has(obj.agent.trim()))) return false;
      if (obj.issuer !== undefined && (typeof obj.issuer !== "string" || !ALLOWED.has(obj.issuer.trim()))) return false;
    }
    return true;
  },
};
