function isOwnerPersonalMeta(metadata: string | null, requireExplicitSelf: boolean): boolean {
  if (metadata === null || metadata.trim() === "") return !requireExplicitSelf;
  try {
    const parsed = JSON.parse(metadata) as Record<string, unknown>;
    if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) return false;
    const origin = parsed.launch_origin;
    if (requireExplicitSelf ? origin !== "self" : (origin !== undefined && origin !== null && origin !== "self")) return false;
    if (parsed.account === "separate") return false;
    if (parsed.subsidiary_id !== undefined && parsed.subsidiary_id !== null && parsed.subsidiary_id !== "") return false;
    if (parsed.consult_api !== undefined && parsed.consult_api !== null && parsed.consult_api !== "") return false;
    return true;
  } catch {
    return false;
  }
}

export default {
  post(
    result: ReadonlyArray<{ session_id: string }>,
    sessions: ReadonlyArray<{ id: string; status: string; metadata: string | null }>,
    _projectCodeForRepo?: unknown,
    options?: { readonly requireExplicitSelf?: boolean },
  ): boolean {
    const requireExplicitSelf = options?.requireExplicitSelf === true;
    const expectedIds = new Set(
      sessions.filter((s) => s.status === "active" && isOwnerPersonalMeta(s.metadata, requireExplicitSelf)).map((s) => s.id),
    );
    if (result.length !== expectedIds.size) return false;
    return result.every((item) => expectedIds.has(item.session_id));
  },
};
