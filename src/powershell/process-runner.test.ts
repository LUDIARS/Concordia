import { tmpdir } from "node:os";
import { describe, expect, it } from "vitest";
import { powerShellArguments, powerShellEnvironment, runPowerShellProcess } from "./process-runner.js";

describe("PowerShell process arguments (CC-PSRUN-03)", () => {
  it("runs 5.1 without profile or prompts and passes the text encoded", () => {
    const args = powerShellArguments('Write-Output "あ"');
    expect(args.slice(0, 6)).toEqual(["-NoLogo", "-NoProfile", "-NonInteractive", "-OutputFormat", "Text", "-Command"]);
    expect(args[6]).not.toContain('"');
    const encoded = /FromBase64String\('([^']+)'\)/.exec(args[6]!)![1]!;
    expect(Buffer.from(encoded, "base64").toString("utf16le")).toContain('Write-Output "あ"');
  });

  it("keeps the longest accepted command inside the Windows command line limit", () => {
    expect(powerShellArguments("あ".repeat(6000)).join(" ").length).toBeLessThan(32_000);
  });

  it("passes only basic Windows variables to the child", () => {
    expect(powerShellEnvironment({
      SystemRoot: "C:\\Windows", Path: "C:\\bin", DISCORD_TOKEN: "x", CONCORDIA_SECRET_KEY: "y",
      EXCUBITOR_SERVICE_CONFIG_JSON: "{}", PSModulePath: "pwsh7",
    })).toEqual({ SystemRoot: "C:\\Windows", Path: "C:\\bin" });
  });
});

describe.runIf(process.platform === "win32")("running Windows PowerShell (CC-PSRUN-03)", () => {
  const run = (command: string, over: { timeoutMs?: number; maxOutputBytes?: number } = {}) => runPowerShellProcess({
    command,
    cwd: tmpdir(),
    timeoutMs: over.timeoutMs ?? 30_000,
    maxOutputBytes: over.maxOutputBytes ?? 64 * 1024,
    env: { ...process.env, PSRUN_TEST_TOKEN: "must-not-reach-child" },
  });

  it("round-trips UTF-8 output and reports success", async () => {
    const result = await run("Write-Output 'こんにちは 世界'; $PSVersionTable.PSVersion.Major");
    expect(result.stdout.split(/\r?\n/).filter(Boolean)).toEqual(["こんにちは 世界", "5"]);
    expect(result).toMatchObject({ exitCode: 0, timedOut: false, stderr: "" });
  }, 40_000);

  it("keeps explicit exit codes and native command exit codes", async () => {
    expect((await run("exit 3")).exitCode).toBe(3);
    expect((await run("& \"$env:SystemRoot\\System32\\where.exe\" no-such-command-psrun")).exitCode).toBe(1);
  }, 40_000);

  it("returns errors as readable text on stderr with a failing exit code", async () => {
    const result = await run("Get-Item C:\\no-such-psrun-path");
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain("no-such-psrun-path");
    expect(result.stderr).not.toContain("CLIXML");
  }, 40_000);

  it("passes quotes through and reports syntax errors in UTF-8", async () => {
    const quoted = await run("Write-Output \"a 'b' c\"");
    expect(quoted.stdout.trim()).toBe("a 'b' c");
    const broken = await run("if (");
    expect(broken.exitCode).toBe(1);
    expect(broken.stderr).not.toContain("\uFFFD");
    expect(broken.stderr).toContain("ParseException");
  }, 40_000);

  it("does not give the child the parent's secrets", async () => {
    const result = await run("\"[$env:PSRUN_TEST_TOKEN]\"");
    expect(result.stdout.trim()).toBe("[]");
  }, 40_000);

  it("stops a command that exceeds the time limit", async () => {
    const result = await run("Start-Sleep -Seconds 60", { timeoutMs: 3_000 });
    expect(result).toMatchObject({ timedOut: true, exitCode: null });
    expect(result.durationMs).toBeLessThan(20_000);
  }, 40_000);

  it("caps the captured output at whole lines", async () => {
    const result = await run("1..2000 | ForEach-Object { \"line $_\" }", { maxOutputBytes: 1_000 });
    expect(result.stdoutTruncated).toBe(true);
    expect(Buffer.byteLength(result.stdout)).toBeLessThanOrEqual(1_000);
    expect(result.stdout.endsWith("\n")).toBe(true);
  }, 40_000);
});
