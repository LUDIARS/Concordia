import type { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { z } from "zod";

interface SettingsCallResult {
  ok: boolean;
  status: number;
  body: unknown;
}

type SettingsCall = (
  method: "GET",
  path: string,
  body?: unknown,
) => Promise<SettingsCallResult>;

/**
 * HTTP owns validation, persistence and secret redaction; MCP only adapts the request.
 *
 * 設定の更新 (PUT /v1/admin/settings) とチームの更新 (PATCH /v1/teams/:id) は MCP ツールにしない。
 * MCP は AI セッションに渡る面で、
 * AI セッション自身が設定・チームのルールを書き換えられると本人の判断を経ない変更になる
 * (設計 v0.3 第 1 部 §6「認可の規則」/ 第 3 部「権限を外す実行と認証情報」)。
 * どちらも WebUI か管理トークンを持つ本人の操作に限る。 ここに残すのは読み取りだけ。
 */
export function registerSettingsTools(server: McpServer, call: SettingsCall): void {
  const readAnnotations = { readOnlyHint: true, openWorldHint: false };
  const result = (response: SettingsCallResult) => ({
    ...(response.ok ? {} : { isError: true }),
    content: [{ type: "text" as const, text: JSON.stringify({
      status: response.status,
      body: response.body,
    }, null, 2) }],
  });

  server.registerTool("concordia_get_settings", {
    description: "Read Cc settings, definitions and value sources. Secret values are redacted by the settings API. Read-only: settings cannot be changed from an AI session; ask the user to change them in the Cc WebUI.",
    inputSchema: {},
    annotations: readAnnotations,
  }, async () => result(await call("GET", "/v1/admin/settings")));

  server.registerTool("concordia_list_teams", {
    description: "Read Cc teams and their repository lists/settings. Omit subsidiary_id for headquarters, or explicitly select a subsidiary. Read-only: team settings and rules cannot be changed from an AI session; ask the user to change them in the Cc WebUI.",
    inputSchema: { subsidiary_id: z.string().trim().min(1).max(120).optional() },
    annotations: readAnnotations,
  }, async ({ subsidiary_id }) => result(await call("GET",
    `/v1/teams${subsidiary_id ? `?subsidiary_id=${encodeURIComponent(subsidiary_id)}` : ""}`)));
}
