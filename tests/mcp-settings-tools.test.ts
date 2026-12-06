import { describe, expect, it, vi } from "vitest";
import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { registerSettingsTools } from "../src/mcp/settings-tools.js";

function setup() {
  const server = new McpServer({ name: "settings-test", version: "1" });
  const call = vi.fn(async (_method: string, _path: string, _body?: unknown) => ({
    ok: true, status: 200, body: {} as unknown,
  }));
  registerSettingsTools(server, call);
  // Match the existing core MCP test's SDK inspection boundary.
  const tools = (server as unknown as { _registeredTools: Record<string, {
    handler: (input: Record<string, unknown>) => Promise<{ isError?: boolean; content: { text: string }[] }>;
  }> })._registeredTools;
  return { call, tools };
}

describe("settings MCP HTTP boundary", () => {
  it("exposes only read tools to AI sessions", () => {
    // 設計 v0.3 第 1 部 §6: 設定・チームのルールの変更は AI セッションから呼べない面に限る。
    const { tools } = setup();
    expect(Object.keys(tools).sort()).toEqual(["concordia_get_settings", "concordia_list_teams"]);
  });

  it("reads settings through the existing API", async () => {
    const { call, tools } = setup();
    await tools.concordia_get_settings.handler({});
    expect(call).toHaveBeenCalledWith("GET", "/v1/admin/settings");
  });

  it("reads teams and encodes the subsidiary scope", async () => {
    const { call, tools } = setup();
    await tools.concordia_list_teams.handler({ subsidiary_id: "a/b" });
    expect(call).toHaveBeenCalledWith("GET", "/v1/teams?subsidiary_id=a%2Fb");
  });

  it("surfaces API failures as errors", async () => {
    const { call, tools } = setup();
    call.mockResolvedValue({ ok: false, status: 503, body: { error: "unavailable" } });
    const result = await tools.concordia_get_settings.handler({});
    expect(result.isError).toBe(true);
    expect(JSON.parse(result.content[0].text).status).toBe(503);
  });
});
