import { beforeEach, describe, expect, it, vi } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { createPowerShellAudit } from "../db/powershell-audit.js";
import { StaffRepo } from "../db/staff-repo.js";
import { authorizeStaffCapability } from "../staff/capability-authorization.js";
import { bindInputAuthority, parseOwnerPrincipal } from "../staff/owner-principal.js";
import { createPowerShellRunner, type PowerShellRunnerDeps } from "./run-command.js";
import { readPowerShellSettings } from "./settings.js";
import type { PowerShellExecution, PowerShellRequest } from "./types.js";

const OPERATOR = "100000000000000001";
const OTHER_EXECUTIVE = "100000000000000002";
const MANAGER = "100000000000000003";

const done: PowerShellExecution = {
  exitCode: 0, timedOut: false, stdout: "ok\n", stderr: "",
  stdoutTruncated: false, stderrTruncated: false, durationMs: 12,
};

function setup(over: Partial<PowerShellRunnerDeps> = {}, env: NodeJS.ProcessEnv = { CONCORDIA_POWERSHELL_OPERATOR_IDS: OPERATOR }) {
  const db = makeTestDb();
  const staff = new StaffRepo(db);
  for (const [id, role] of [[OPERATOR, "executive"], [OTHER_EXECUTIVE, "executive"], [MANAGER, "manager"]] as const) {
    staff.touch({ platform: "discord", platformUserId: id });
    staff.update("discord", id, { role });
  }
  // host_shell は持ち主だけ。 執行役員の 2 人を持ち主にし、 管理職は持ち主にしない。
  const owners = bindInputAuthority(parseOwnerPrincipal({ ownerDiscordIds: `${OPERATOR},${OTHER_EXECUTIVE}` }));
  const audit = createPowerShellAudit(db);
  const execute = vi.fn(async () => done);
  const runner = createPowerShellRunner({
    hasHostShellRole: (userId) => authorizeStaffCapability(staff, owners, "discord", userId, "host_shell").allowed,
    settings: () => readPowerShellSettings(env),
    defaultCwd: () => "C:\\work",
    isDirectory: async () => true,
    execute,
    audit,
    environment: () => env,
    knownSecrets: () => [],
    log: { info: () => {}, warn: () => {} },
    ...over,
  });
  return { runner, audit, execute };
}

function request(over: Partial<PowerShellRequest> = {}): PowerShellRequest {
  return {
    actor: { platform: "discord", userId: OPERATOR },
    route: "slash",
    subsidiary: false,
    command: "Get-Date",
    origin: { guildId: "g1", channelId: "c1", messageId: "m1" },
    ...over,
  };
}

describe("PowerShell run use case: who may run (CC-PSRUN-01)", () => {
  it("runs for the designated executive and records the whole request", async () => {
    const { runner, audit, execute } = setup();
    expect(await runner.run(request())).toEqual({ kind: "completed", execution: done });
    expect(execute).toHaveBeenCalledWith(expect.objectContaining({ command: "Get-Date", cwd: "C:\\work", timeoutMs: 60_000 }));
    expect(audit.list(10)).toEqual([expect.objectContaining({
      actorPlatform: "discord", actorId: OPERATOR, route: "slash", guildId: "g1", channelId: "c1", messageId: "m1",
      commandText: "Get-Date", verdict: "allowed", status: "completed", exitCode: 0, durationMs: 12, workingDir: "C:\\work",
    })]);
  });

  it.each([
    ["an executive who is not designated", { actor: { platform: "discord" as const, userId: OTHER_EXECUTIVE } }],
    ["a manager", { actor: { platform: "discord" as const, userId: MANAGER } }],
    ["an unregistered user", { actor: { platform: "discord" as const, userId: "999999" } }],
    ["a Slack user", { actor: { platform: "slack" as const, userId: OPERATOR } }],
    ["a subsidiary bot", { subsidiary: true }],
  ])("denies %s and records the denial", async (_label, over) => {
    const { runner, audit, execute } = setup();
    expect(runner.canRun(request(over))).toBe(false);
    expect((await runner.run(request(over))).kind).toBe("denied");
    expect(execute).not.toHaveBeenCalled();
    expect(audit.list(10)).toEqual([expect.objectContaining({ verdict: "denied", status: "not_run" })]);
  });

  it("denies a designated user who is not the owner", async () => {
    const { runner } = setup({}, { CONCORDIA_POWERSHELL_OPERATOR_IDS: MANAGER });
    expect((await runner.run(request({ actor: { platform: "discord", userId: MANAGER } }))).kind).toBe("denied");
  });

  it("denies everyone while no operator is configured", async () => {
    const { runner, execute } = setup({}, {});
    expect((await runner.run(request())).kind).toBe("denied");
    expect(execute).not.toHaveBeenCalled();
  });
});

describe("PowerShell run use case: inspection and audit (CC-PSRUN-04 / 06)", () => {
  it("blocks secret commands without storing the command text", async () => {
    const { runner, audit, execute } = setup();
    const outcome = await runner.run(request({ command: "Get-Content .env" }));
    expect(outcome).toEqual({ kind: "blocked", categories: ["secret_file"] });
    expect(execute).not.toHaveBeenCalled();
    const [entry] = audit.list(1);
    expect(entry).toMatchObject({ verdict: "blocked", blockCategories: ["secret_file"], commandText: null, commandLength: 16 });
  });

  it("redacts secrets in the stored command and in both output streams", async () => {
    const known = ["known-secret-value-1"];
    const { runner, audit } = setup({
      knownSecrets: () => known,
      execute: async () => ({ ...done, stdout: `v=${known[0]}`, stderr: "password=hunter2hunter2" }),
    });
    const outcome = await runner.run(request({ command: `Write-Output '${known[0]}'` }));
    expect(JSON.stringify(outcome)).not.toContain(known[0]);
    expect(JSON.stringify(outcome)).not.toContain("hunter2");
    expect(audit.list(1)[0]!.commandText).toBe("Write-Output '[REDACTED]'");
  });

  it("does not execute when the request cannot be recorded", async () => {
    const execute = vi.fn(async () => done);
    const { runner } = setup({
      execute,
      audit: { record: () => { throw new Error("disk full"); }, finish: () => {}, list: () => [] },
    });
    await expect(runner.run(request())).rejects.toThrow("disk full");
    expect(execute).not.toHaveBeenCalled();
  });

  it.each([["", 0], ["x".repeat(6001), 6001]])("rejects an unusable command (length %#)", async (command, length) => {
    const { runner, audit, execute } = setup();
    expect((await runner.run(request({ command }))).kind).toBe("rejected");
    expect(execute).not.toHaveBeenCalled();
    expect(audit.list(1)[0]).toMatchObject({ verdict: "rejected", commandLength: length });
  });

  it("rejects a missing working folder instead of falling back", async () => {
    const { runner, execute } = setup({ isDirectory: async () => false });
    expect((await runner.run(request())).kind).toBe("rejected");
    expect(execute).not.toHaveBeenCalled();
  });

  it("runs one command at a time and frees the slot afterwards", async () => {
    let release!: () => void;
    const gate = new Promise<void>((resolve) => { release = resolve; });
    const execute = vi.fn(async () => { await gate; return done; });
    const { runner } = setup({ execute });
    const first = runner.run(request());
    expect((await runner.run(request())).kind).toBe("rejected");
    release();
    expect((await first).kind).toBe("completed");
    expect((await runner.run(request())).kind).toBe("completed");
    expect(execute).toHaveBeenCalledTimes(2);
  });

  it("records timeouts and start failures", async () => {
    const timedOut = setup({ execute: async () => ({ ...done, exitCode: null, timedOut: true }) });
    await timedOut.runner.run(request());
    expect(timedOut.audit.list(1)[0]).toMatchObject({ status: "timed_out", exitCode: null });
    const failing = setup({ execute: async () => { throw new Error("spawn ENOENT"); } });
    expect(await failing.runner.run(request())).toEqual({ kind: "failed", reason: "spawn ENOENT" });
    expect(failing.audit.list(1)[0]).toMatchObject({ status: "error" });
  });
});

describe("PowerShell settings (CC-PSRUN-03)", () => {
  it("defaults to 60 seconds and rejects out-of-range values", () => {
    expect(readPowerShellSettings({})).toMatchObject({ ok: true, settings: { timeoutMs: 60_000, cwd: null } });
    for (const value of ["0", "601", "abc", "1.5"]) {
      expect(readPowerShellSettings({ CONCORDIA_POWERSHELL_TIMEOUT_SEC: value }).ok).toBe(false);
    }
    expect(readPowerShellSettings({ CONCORDIA_POWERSHELL_TIMEOUT_SEC: "600", CONCORDIA_POWERSHELL_CWD: "E:\\work" }))
      .toMatchObject({ ok: true, settings: { timeoutMs: 600_000, cwd: "E:\\work" } });
  });
});
