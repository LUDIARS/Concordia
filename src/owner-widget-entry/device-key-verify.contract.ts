export default {
  post(
    result: { ok: boolean; reason?: string; key?: Record<string, unknown> },
    presented: string | null | undefined,
    keys: ReadonlyArray<{ id: string; revoked_at: number | null }>,
  ): boolean {
    const active = keys.filter((k) => k.revoked_at === null);
    if (active.length === 0) {
      return result.ok === false && result.reason === "no_active_keys";
    }
    if (typeof presented !== "string" || presented.trim() === "") {
      return result.ok === false && result.reason === "missing";
    }
    if (result.ok) {
      if (!result.key || typeof result.key.id !== "string") return false;
      if ("key_hash" in result.key) return false;
      return active.some((k) => k.id === result.key!.id);
    }
    return result.reason === "invalid" || result.reason === "revoked";
  },
};
