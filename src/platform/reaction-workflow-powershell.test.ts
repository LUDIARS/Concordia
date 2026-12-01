import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterAll, beforeAll, describe, expect, it, vi } from "vitest";
import type { PowerShellOutcome, PowerShellRunnerPort } from "../powershell/types.js";
import { workflowActionCapability, workflowActionSubsidiaryAllowed } from "./reaction-workflow-capability.js";
import {
  classifyReactionWorkflow,
  ReactionWorkflowRunner,
  writeCustomWorkflows,
  type ReactionWorkflowDeps,
  type ReactionWorkflowInput,
  type WorkflowResultRelay,
} from "./reaction-workflow.js";

const completed: PowerShellOutcome = {
  kind: "completed",
  execution: {
    exitCode: 0, timedOut: false, stdout: "done", stderr: "",
    stdoutTruncated: false, stderrTruncated: false, durationMs: 5,
  },
};

describe("👈 🙏 are reserved for PowerShell (CC-PSRUN-01 / 02)", () => {
  let temp = "";
  let customWorkflowsPath = "";

  beforeAll(async () => {
    temp = await mkdtemp(join(tmpdir(), "psrun-rwf-"));
    customWorkflowsPath = join(temp, "custom-reaction-workflows.json");
    // 既存の割り当て (👈 = Memoria にメモ、🙏 = 残作業の洗い出し、自由プロンプト) は上書きされる。
    await writeCustomWorkflows(customWorkflowsPath, [
      { kind: "skill", emoji: "👈", skill: "memoria-note", mode: "headless", action: "memoria-note" },
      { kind: "skill", emoji: "🙏", skill: "remaining-enumerate", mode: "inject", action: "enumerate-remaining" },
      { emoji: "🙏", label: "mine", prompt: "custom prompt" },
    ]);
  });
  afterAll(async () => {
    await rm(temp, { recursive: true, force: true });
  });

  function setup(over: Partial<ReactionWorkflowDeps> = {}, allowed = true) {
    const run = vi.fn(async () => completed);
    const powerShell: PowerShellRunnerPort = { canRun: () => allowed, run };
    const runHeadless = vi.fn(async () => ({ ok: true, exit_code: 0, stdout: "", stderr: "", duration_ms: 1 }));
    const emitInject = vi.fn();
    const runner = new ReactionWorkflowRunner({
      runHeadless,
      emitInject,
      powerShell,
      workspaceRoot: temp,
      customWorkflowsPath,
      enabled: true,
      hasCapability: () => true,
      log: { info: () => {}, warn: () => {} },
      now: () => 1_000_000,
      ...over,
    });
    const accepted: string[] = [];
    const results: WorkflowResultRelay[] = [];
    const fire = (input: Partial<ReactionWorkflowInput> = {}) => runner.handle(
      { ...base, ...input },
      (action) => accepted.push(action),
      (_action, result) => results.push(result),
    );
    return { fire, run, runHeadless, emitInject, accepted, results };
  }

  const base: ReactionWorkflowInput = {
    dedupeKey: "m1", sourceMessageId: "m1", platform: "discord", reactionOnMessage: true,
    shareSource: { channelId: "c1", messageId: "m1" },
    emoji: "👈", userId: "u1", messageText: "```powershell\nGet-Date\n```", authorLabel: "a",
    repoPath: null, sessionActive: true, sessionId: "s1",
  };

  it.each(["👈", "🙏", "👈🏽", "🙏🏿"])("runs the code block for %s instead of any older assignment", async (emoji) => {
    const t = setup();
    await t.fire({ emoji });
    expect(t.run).toHaveBeenCalledWith(expect.objectContaining({
      command: "Get-Date", route: "reaction", subsidiary: false,
      actor: { platform: "discord", userId: "u1" }, origin: { channelId: "c1", messageId: "m1" },
    }));
    expect(t.runHeadless).not.toHaveBeenCalled();
    expect(t.emitInject).not.toHaveBeenCalled();
    expect(t.accepted).toEqual(["powershell-run"]);
    expect(t.results[0]!.reply?.content).toContain("終了コード 0");
  });

  it("cannot be reassigned by settings, and other emoji cannot be mapped to it", () => {
    expect(classifyReactionWorkflow("👈", { "👈": "memoria-note" })).toBe("powershell-run");
    expect(classifyReactionWorkflow("🙏", { "🙏": "enumerate-remaining" })).toBe("powershell-run");
    expect(classifyReactionWorkflow("🔥", { "🔥": "powershell-run" })).toBeNull();
    expect(classifyReactionWorkflow("👀", { "👀": "powershell-run" })).toBe("memoria-note");
    expect(classifyReactionWorkflow("👀")).toBe("memoria-note");
  });

  it("keeps its permission and subsidiary rules regardless of policy overrides", () => {
    const loosened = { "powershell-run": { capability: "none" as const, subsidiary: true } };
    expect(workflowActionCapability("powershell-run", loosened)).toBe("host_shell");
    expect(workflowActionSubsidiaryAllowed("powershell-run", loosened)).toBe(false);
  });

  it("runs once when the same person adds both emoji to one message", async () => {
    const t = setup();
    await t.fire({ emoji: "👈" });
    await t.fire({ emoji: "🙏" });
    expect(t.run).toHaveBeenCalledTimes(1);
  });

  it("never runs for a standalone emoji post", async () => {
    const t = setup();
    await t.fire({ reactionOnMessage: undefined });
    expect(t.run).not.toHaveBeenCalled();
    expect(t.results[0]).toMatchObject({ ok: false });
  });

  it("stays silent on a subsidiary bot", async () => {
    const t = setup({ subsidiary: true });
    await t.fire();
    expect(t.run).not.toHaveBeenCalled();
    expect(t.results).toEqual([]);
  });

  it("refuses Slack and unwired runtimes", async () => {
    const slack = setup();
    await slack.fire({ platform: "slack" });
    expect(slack.run).not.toHaveBeenCalled();
    expect(slack.results[0]!.text).toContain("本社の Discord");
    const unwired = setup({ powerShell: undefined });
    await unwired.fire();
    expect(unwired.results[0]!.text).toContain("有効になっていません");
  });

  it("does nothing while the reaction workflow is off", async () => {
    const t = setup({ enabled: false });
    await t.fire();
    expect(t.run).not.toHaveBeenCalled();
  });

  it("sends an unauthorized request to the audit path without announcing acceptance", async () => {
    const denied: PowerShellOutcome = { kind: "denied", reason: "権限がありません" };
    const run = vi.fn(async () => denied);
    const t = setup({ powerShell: { canRun: () => false, run } });
    await t.fire();
    expect(run).toHaveBeenCalledTimes(1);
    expect(t.accepted).toEqual([]);
    expect(t.results[0]).toMatchObject({ ok: false, text: "⚠️ 権限がありません" });
  });

  it.each(["Get-Date", "`Get-Date`", "ありがとうございます。助かりました。"])(
    "does not run %j because it has no code block",
    async (messageText) => {
      const t = setup();
      await t.fire({ emoji: "🙏", messageText });
      expect(t.run).not.toHaveBeenCalled();
      expect(t.accepted).toEqual([]);
      expect(t.results[0]).toMatchObject({ ok: false });
      expect(t.results[0]!.text).toContain("コードブロックが無い");
    },
  );

  it("explains why an authorized request has nothing to run", async () => {
    const t = setup();
    await t.fire({ messageText: "```bash\nls\n```" });
    expect(t.run).not.toHaveBeenCalled();
    expect(t.accepted).toEqual([]);
    expect(t.results[0]!.text).toContain("以外の言語");
  });

  it("does not execute the result reply when it is reacted to", async () => {
    const t = setup();
    await t.fire();
    const replyText = t.results[0]!.reply!.content;
    await t.fire({ dedupeKey: "m2", messageText: replyText });
    expect(t.run).toHaveBeenCalledTimes(1);
  });
});
