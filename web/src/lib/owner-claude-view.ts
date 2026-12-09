// Deliberately scoped to a direct local browser tab, not the shared admin token.
export function ownerClaudeLocalUi(): boolean {
  return typeof window !== "undefined" && ["localhost", "127.0.0.1", "[::1]"].includes(window.location.hostname);
}
export function ownerClaudeHeaders(): Record<string, string> {
  if (!ownerClaudeLocalUi()) return {};
  try {
    const token = window.sessionStorage.getItem("cc.ownerClaudeViewToken") ?? "";
    return /^[a-f0-9]{64}$/.test(token) ? { "x-cc-owner-claude-view": token } : {};
  } catch { return {}; }
}
export function setOwnerClaudeViewToken(token: string): boolean {
  if (!ownerClaudeLocalUi() || (token !== "" && !/^[a-f0-9]{64}$/.test(token))) return false;
  try {
    if (token) window.sessionStorage.setItem("cc.ownerClaudeViewToken", token);
    else window.sessionStorage.removeItem("cc.ownerClaudeViewToken");
    return true;
  } catch { return false; }
}
