import { describe, expect, it, vi } from "vitest";
import type { PowerShellOutcome, PowerShellRunnerPort } from "../../powershell/types.js";
import { commandNamesForRegistration } from "../commands.js";
import { isSubsidiaryAllowedCommand } from "../subsidiary-scope.js";
import powerShellCommand from "./powershell.js";

const completed: PowerShellOutcome = {
  kind: "completed",
  execution: {
    exitCode: 0, timedOut: false, stdout: "@everyone ".repeat(300), stderr: "",
    stdoutTruncated: false, stderrTruncated: false, durationMs: 5,
  },
};

function setup(options: { allowed?: boolean; inThread?: boolean; threadFails?: boolean; subsidiaryId?: string } = {}) {
  const outcome: PowerShellOutcome = options.allowed === false ? { kind: "denied", reason: "権限がありません" } : completed;
  const run = vi.fn(async () => outcome);
  const runner: PowerShellRunnerPort = { canRun: () => options.allowed !== false, run };
  const send = vi.fn(async () => {});
  const startThread = vi.fn(async () => {
    if (options.threadFails) throw new Error("missing permission");
    return { send };
  });
  const interaction = {
    id: "i1", guildId: "g1", channelId: "c1", user: { id: "u1" },
    channel: { isThread: () => options.inThread === true },
    options: { getString: () => "Get-Date" },
    reply: vi.fn(async () => {}),
    deferReply: vi.fn(async () => {}),
    editReply: vi.fn(async () => ({ startThread })),
  };
  const deps = { powerShell: runner, subsidiaryId: options.subsidiaryId ?? null, log: { info: vi.fn(), warn: vi.fn() } };
  const execute = () => powerShellCommand.execute(interaction as never, deps as never);
  return { execute, interaction, run, send, startThread };
}

describe("/powershell (CC-PSRUN-01 / 05)", () => {
  it("is registered for the head office only", () => {
    expect(commandNamesForRegistration()).toContain("powershell");
    expect(commandNamesForRegistration({ subsidiary: true })).not.toContain("powershell");
    expect(isSubsidiaryAllowedCommand("powershell")).toBe(false);
  });

  it("replies inside the thread it was run in, without pinging anyone", async () => {
    const t = setup({ inThread: true });
    await t.execute();
    expect(t.run).toHaveBeenCalledWith({
      actor: { platform: "discord", userId: "u1" }, route: "slash", subsidiary: false, command: "Get-Date",
      origin: { guildId: "g1", channelId: "c1", messageId: "i1" },
    });
    expect(t.interaction.deferReply).toHaveBeenCalledWith({ ephemeral: false });
    const [reply] = t.interaction.editReply.mock.calls[0] as unknown as [{ content: string; files: unknown[]; allowedMentions: unknown }];
    expect(reply.content.length).toBeLessThanOrEqual(2000);
    expect(reply.files).toHaveLength(1);
    expect(reply.allowedMentions).toEqual({ parse: [], repliedUser: false });
    expect(t.startThread).not.toHaveBeenCalled();
  });

  it("opens a thread for the result outside a thread", async () => {
    const t = setup();
    await t.execute();
    expect(t.startThread).toHaveBeenCalledTimes(1);
    expect(t.send).toHaveBeenCalledTimes(1);
  });

  it("keeps the result in the reply when a thread cannot be created", async () => {
    const t = setup({ threadFails: true });
    await t.execute();
    expect(t.interaction.editReply).toHaveBeenCalledTimes(2);
  });

  it("answers an unauthorized user privately and still records the attempt", async () => {
    const t = setup({ allowed: false });
    await t.execute();
    expect(t.interaction.deferReply).toHaveBeenCalledWith({ ephemeral: true });
    expect(t.run).toHaveBeenCalledTimes(1);
    expect(t.startThread).not.toHaveBeenCalled();
  });

  it("refuses on a subsidiary bot without calling the runner", async () => {
    const t = setup({ subsidiaryId: "sub-1" });
    await t.execute();
    expect(t.run).not.toHaveBeenCalled();
    expect(t.interaction.reply).toHaveBeenCalledWith(expect.objectContaining({ ephemeral: true }));
  });
});
