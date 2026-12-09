import { describe, expect, it } from "vitest";
import { emptyOrgKeyCallUsage } from "./budget-settlement.js";
import { claudeOneShotUsage } from "./one-shot-usage.js";

function result(modelUsage: unknown, fetches = 0): unknown {
  return { type: "result", subtype: "success", usage: { server_tool_use: { web_fetch_requests: fetches } }, modelUsage };
}

describe("claudeOneShotUsage", () => {
  it("modelUsage を精算の usage にする (キャッシュ書き込みは 5 分・1 時間の内訳を使う)", () => {
    const event = result({
      "claude-haiku-5-5": {
        inputTokens: 2, outputTokens: 4, cacheReadInputTokens: 649, cacheCreationInputTokens: 3716, webSearchRequests: 1,
        cacheCreationEphemeral5mInputTokens: 0, cacheCreationEphemeral1hInputTokens: 3716, costUSD: 0.001,
      },
    }, 2);
    expect(claudeOneShotUsage(event, "claude-haiku-5-5")).toEqual({
      model: "claude-haiku-5-5",
      usage: { inputTokens: 2, outputTokens: 4, cacheReadTokens: 649, cacheWrite5mTokens: 0, cacheWrite1hTokens: 3716, webSearchRequests: 1, webFetchRequests: 2 },
    });
  });

  it("内訳が無ければキャッシュ書き込みを全部 1 時間 (高い方) として数える", () => {
    const event = result({ "claude-sonnet-5": { inputTokens: 1, outputTokens: 1, cacheCreationInputTokens: 100 } });
    expect(claudeOneShotUsage(event, "claude-sonnet-5")!.usage).toMatchObject({ cacheWrite5mTokens: 0, cacheWrite1hTokens: 100 });
  });

  it("複数のモデルは足し合わせ、 一番高いモデルで精算する。 単価の無いモデルがあればそれ (見積もり額で確定する)", () => {
    const two = result({
      "claude-haiku-4-5": { inputTokens: 10, outputTokens: 1 },
      "claude-opus-5-5": { inputTokens: 5, outputTokens: 2 },
    });
    expect(claudeOneShotUsage(two, "claude-haiku-4-5")).toMatchObject({ model: "claude-opus-5-5", usage: { inputTokens: 15, outputTokens: 3 } });
    const unpriced = result({ "claude-opus-5-5": { inputTokens: 5 }, "claude-new-9": { inputTokens: 1 } });
    expect(claudeOneShotUsage(unpriced, "claude-opus-5-5")!.model).toBe("claude-new-9");
  });

  it("API を呼ぶ前に終わった (modelUsage が空) ときは 0 と頼んだモデル", () => {
    expect(claudeOneShotUsage(result({}), "claude-sonnet-5")).toEqual({ model: "claude-sonnet-5", usage: emptyOrgKeyCallUsage() });
  });

  it("壊れた値・result でない出来事・modelUsage が無いときは null (見積もり額のまま)", () => {
    expect(claudeOneShotUsage(result({ "claude-sonnet-5": { inputTokens: -1 } }), "m")).toBeNull();
    expect(claudeOneShotUsage(result({ "claude-sonnet-5": { inputTokens: 1.5 } }), "m")).toBeNull();
    expect(claudeOneShotUsage(result({ "claude-sonnet-5": "x" }), "m")).toBeNull();
    expect(claudeOneShotUsage({ type: "assistant" }, "m")).toBeNull();
    expect(claudeOneShotUsage({ type: "result" }, "m")).toBeNull();
    expect(claudeOneShotUsage(result({ "claude-sonnet-5": { inputTokens: 1 } }, -1), "m")).toBeNull();
  });
});
