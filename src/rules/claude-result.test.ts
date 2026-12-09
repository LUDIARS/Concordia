import { describe, expect, it } from "vitest";
import { claudeJsonOutcome, parseClaudeResultEvent } from "./claude-result.js";

describe("claude -p の json の出力", () => {
  it("成功の result から最後の回答の文だけを返す", () => {
    const stdout = JSON.stringify({ type: "result", subtype: "success", is_error: false, result: "答え", modelUsage: {} });
    expect(claudeJsonOutcome(stdout, 0)).toMatchObject({ ok: true, stdout: "答え", errorText: "", event: { type: "result" } });
  });

  it("予算切れ・エラーの result は失敗にし、 理由を stderr へ回す", () => {
    const stdout = JSON.stringify({ type: "result", subtype: "error_max_budget_usd", is_error: true, errors: ["budget"] });
    expect(claudeJsonOutcome(stdout, 1)).toMatchObject({ ok: false, stdout: "", errorText: "error_max_budget_usd\nbudget" });
    const failedExit = JSON.stringify({ type: "result", subtype: "success", is_error: false, result: "x" });
    expect(claudeJsonOutcome(failedExit, 1).ok).toBe(false);
  });

  it("result の形でない出力はそのまま返し、 出来事は無い", () => {
    expect(claudeJsonOutcome("plain text", 0)).toEqual({ ok: true, stdout: "plain text", errorText: "", event: null });
    expect(claudeJsonOutcome("", 1)).toEqual({ ok: false, stdout: "", errorText: "", event: null });
  });

  it("stream-json は最後の result の行を読む (前置きの行は飛ばす)", () => {
    const lines = ["notice", JSON.stringify({ type: "assistant" }), JSON.stringify({ type: "result", subtype: "success", result: "ok" })].join("\n");
    expect(parseClaudeResultEvent(lines)).toMatchObject({ type: "result", result: "ok" });
    expect(parseClaudeResultEvent("notice\n{bad")).toBeNull();
  });
});
