// vitest.config.ts は isolate:false なので module registry がファイル間で共有される。
// 先に別ファイルが本物の依存で読んだ実装が残っていると、この file の vi.mock が効かず
// 本物の CLI 起動が走る (全体実行でだけ落ちる)。各テストで resetModules して
// import し直し、この file の mock 実体だけを見るようにする (context-report.test.ts と同じ形)。
import { beforeEach, describe, expect, it, vi } from "vitest";
import { separateAccountTextModel } from "./separate-account-text-model.js";

vi.mock("./claude-runner.js", () => ({ runClaude: vi.fn() }));
vi.mock("./patrol-codex-runner.js", () => ({ runTextCodex: vi.fn() }));
// 個人契約の残量は読まない。 読もうとしたら落ちるようにしておく。
vi.mock("../delegation/model-tier-usage.js", () => ({
  collectModelQuotaSnapshot: vi.fn(() => { throw new Error("personal quota must not be read"); }),
}));
let runClaude: typeof import("./claude-runner.js")["runClaude"];
let runTextCodex: typeof import("./patrol-codex-runner.js")["runTextCodex"];
let runAvailableText: typeof import("./available-text-runner.js")["runAvailableText"];
const both = { anthropic: true, openai: true };
beforeEach(async () => {
  vi.resetModules();
  ({ runClaude } = await import("./claude-runner.js"));
  ({ runTextCodex } = await import("./patrol-codex-runner.js"));
  ({ runAvailableText } = await import("./available-text-runner.js"));
  vi.clearAllMocks();
  vi.mocked(runTextCodex).mockResolvedValue({ ok: true, stdout: "summary", stderr: "" });
  vi.mocked(runClaude).mockResolvedValue({ ok: true, stdout: "title", stderr: "", exit_code: 0, duration_ms: 1 });
});

describe("separateAccountTextModel", () => {
  it("chooses only among providers whose separate account key is configured", () => {
    expect(separateAccountTextModel({ tier: "high", keys: both })).toEqual({ provider: "claude", role: "sonnet" });
    expect(separateAccountTextModel({ tier: "low", keys: { anthropic: false, openai: true } })).toEqual({ provider: "codex", role: "luna" });
    expect(separateAccountTextModel({ tier: "ultra", keys: { anthropic: true, openai: false } })).toEqual({ provider: "claude", role: "opus" });
    expect(separateAccountTextModel({ tier: "medium", keys: { anthropic: false, openai: false } })).toBeNull();
  });
});

it("uses tool-free Claude first when both keys are configured", async () => {
  expect(await runAvailableText("input", { keys: both })).toMatchObject({ ok: true, stdout: "title" });
  expect(runClaude).toHaveBeenCalledWith("input", expect.objectContaining({ conversationOnly: true, model: expect.stringContaining("sonnet"), signal: expect.any(AbortSignal) }));
  expect(runTextCodex).not.toHaveBeenCalled();
});
it("uses Codex when only the OpenAI key is configured and preserves generated text", async () => {
  expect(await runAvailableText("input", { tier: "low", keys: { anthropic: false, openai: true } })).toMatchObject({ ok: true, stdout: "summary" });
  expect(runClaude).not.toHaveBeenCalled();
  expect(runTextCodex).toHaveBeenCalledWith("input", expect.objectContaining({ model: expect.stringContaining("luna"), purpose: "available-text" }));
});
it("fails closed without launching when no separate account key is configured", async () => {
  const result = await runAvailableText("input", { keys: { anthropic: false, openai: false } });
  expect(result).toMatchObject({ ok: false, stdout: "", separateAccountUnconfigured: true });
  expect(result.stderr).toMatch(/^separate_account_unconfigured/);
  expect(runClaude).not.toHaveBeenCalled(); expect(runTextCodex).not.toHaveBeenCalled();
});
it("does not replay a failed execution on another provider", async () => {
  vi.mocked(runClaude).mockResolvedValue({ ok: false, stdout: "", stderr: "timeout", exit_code: null, duration_ms: 1 });
  expect(await runAvailableText("input", { keys: both })).toMatchObject({ ok: false, stderr: "timeout" });
  expect(runClaude).toHaveBeenCalledTimes(1); expect(runTextCodex).not.toHaveBeenCalled();
});
it("does not launch after cancellation", async () => {
  const controller = new AbortController();
  controller.abort();
  expect(await runAvailableText("input", { signal: controller.signal, keys: both })).toMatchObject({ ok: false });
  expect(runClaude).not.toHaveBeenCalled(); expect(runTextCodex).not.toHaveBeenCalled();
});
