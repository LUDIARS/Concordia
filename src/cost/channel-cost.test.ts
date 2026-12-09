import { describe, it, expect } from "vitest";
import {
  collectChannelCostRows,
  type ChannelCostReader,
} from "./channel-cost.js";
import type { SessionRow } from "../shared/types.js";

function sess(id: string, provider: SessionRow["provider"] = "claude-code"): SessionRow {
  return {
    id,
    provider,
    repo_path: "/x",
    repo_origin: null,
    branch: null,
    host: "h",
    started_at: 0,
    ended_at: null,
    status: "active",
    last_seen_at: 0,
    current_task: null,
    transcript_path: null,
    metadata: null,
    ws_clients: 0,
    target_project: null,
  };
}

describe("collectChannelCostRows", () => {
  const reader: ChannelCostReader = {
    context: async (s) => (s.id === "c" ? null : ({ a: 50000, b: 120000 }[s.id] ?? 0)),
    cost: async (s) => ({ a: 2_000_000, b: 500_000, c: 9_000 }[s.id] ?? 0),
  };

  it("コンテキスト降順 (null は末尾)、 同点はコスト降順で並べる", async () => {
    const rows = await collectChannelCostRows(
      [sess("a"), sess("b"), sess("c")],
      async (id) => (id === "c" ? null : `chan-${id}`),
      reader,
    );
    expect(rows.map((r) => r.sessionId)).toEqual(["b", "a", "c"]);
    expect(rows[0].channelId).toBe("chan-b");
    expect(rows[2].channelId).toBeNull(); // c は未マッピング
    expect(rows[2].contextTokens).toBeNull();
  });

  it("同コンテキストはコスト降順でタイブレーク", async () => {
    const r2: ChannelCostReader = {
      context: async () => 1000,
      cost: async (s) => (s.id === "hi" ? 999 : 111),
    };
    const rows = await collectChannelCostRows([sess("lo"), sess("hi")], async () => null, r2);
    expect(rows.map((r) => r.sessionId)).toEqual(["hi", "lo"]);
  });
});
