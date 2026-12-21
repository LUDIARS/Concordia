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
    result: { ok: boolean; status?: number; error?: string },
    session: { status: string; metadata: string | null } | null | undefined,
    options?: { readonly requireExplicitSelf?: boolean },
  ): boolean {
    if (!session) return result.ok === false && result.status === 404;
    if (session.status !== "active") return result.ok === false && result.status === 409;
    if (!isOwnerPersonalMeta(session.metadata, options?.requireExplicitSelf === true)) return result.ok === false && result.status === 403;
    return result.ok === true;
  },
};
