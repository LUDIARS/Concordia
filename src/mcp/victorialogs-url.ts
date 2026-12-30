/**
 * VictoriaLogs の URL を env から読む。
 *
 * ログを読む MCP サーバ (vestigium-server.ts) と、 Discord のエラー監視 (discord/error-watch-source.ts) の
 * 両方が同じ決め方を使う。 MCP 側が chat の層を読まないよう、 読む側の層 (mcp/) に置く。
 */

/** VictoriaLogs の URL。Concordia 専用の名前を優先し、Vestigium の catalog が配る名前も受ける。 */
export function victoriaLogsUrl(env: Record<string, string | undefined>): string | null {
  const value = (env.CONCORDIA_LOGS_VICTORIALOGS_URL ?? env.VESTIGIUM_VICTORIALOGS_URL ?? "").trim();
  return value || null;
}
