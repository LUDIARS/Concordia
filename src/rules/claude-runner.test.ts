import { describe, it, expect, vi, beforeEach, afterEach } from "vitest";
import { PassThrough } from "node:stream";

/**
 * runClaude の git-bash 候補パス解決 (Windows) が
 * - fs/promises 経由の async access を使う (同期 existsSync を使わない)
 * - 1 度解決したら以後 access を呼ばずメモ化する
 * ことを検証する (id 538 A-5: spawn 経路の existsSync 除去)。
 *
 * spawn 自体はモックし、 実際に claude CLI を起動しない。
 */

const accessMock = vi.fn<(path: string) => Promise<void>>();

vi.mock("node:fs/promises", () => ({
  access: (path: string) => accessMock(path),
}));

vi.mock("@ludiars/one-shot", async (importOriginal) => ({
  ...await importOriginal<typeof import("@ludiars/one-shot")>(),
  spawnOneShot: vi.fn(() => {
    const listeners: Record<string, ((...args: unknown[]) => void)[]> = {};
    const emitter = {
      kill: vi.fn(),
      stdout: new PassThrough(),
      stderr: new PassThrough(),
      on: (event: string, cb: (...args: unknown[]) => void) => {
        (listeners[event] ??= []).push(cb);
        return emitter;
      },
      stdin: new PassThrough(),
    };
    // close 済み (exit_code 0) を次 tick で通知して runClaude の Promise を解決させる.
    queueMicrotask(() => {
      emitter.stdout.end();
      emitter.stderr.end();
      listeners.close?.forEach((cb) => cb(0));
    });
    return emitter;
  }),
}));

vi.mock("../cost/one-shot-recorder.js", () => ({
  recordLocalOneShot: vi.fn(),
}));

// Launch resolution probes PATH asynchronously; keep it out of the access() call counts below.
vi.mock("./claude-launch.js", () => ({
  resolveClaudeLaunch: async () => ({ file: "claude.exe", prefixArgs: [] }),
}));

describe("resolveGitBashPath (via runClaude on win32)", () => {
  const originalPlatform = process.platform;

  beforeEach(() => {
    vi.resetModules();
    accessMock.mockReset();
    Object.defineProperty(process, "platform", { value: "win32" });
  });

  afterEach(() => {
    Object.defineProperty(process, "platform", { value: originalPlatform });
  });

  it("records the same resolved model that is sent to the shared launcher", async () => {
    const { spawnOneShot } = await import("@ludiars/one-shot");
    const { recordLocalOneShot } = await import("../cost/one-shot-recorder.js");
    vi.mocked(spawnOneShot).mockClear();
    vi.mocked(recordLocalOneShot).mockClear();
    const { runClaude } = await import("./claude-runner.js");
    await runClaude("hello", { model: "sonnet", conversationOnly: true });
    const args = vi.mocked(spawnOneShot).mock.calls[0]![1] as string[];
    const model = args[args.indexOf("--model") + 1];
    expect(model).toMatch(/^claude-/);
    expect(recordLocalOneShot).toHaveBeenCalledWith(expect.objectContaining({ model, status: "ok" }));
  });

  it("conversation-only calls use the native executable with tools/customizations disabled", async () => {
    const { spawnOneShot: spawn } = await import("@ludiars/one-shot");
    vi.mocked(spawn).mockClear();
    const { runClaude } = await import("./claude-runner.js");
    await runClaude("相談", { conversationOnly: true, dangerouslySkipPermissions: true });
    const args = vi.mocked(spawn).mock.calls[0]!;
    // PATH 上のネイティブ版を絶対パスで起動する (cmd.exe を挟まない)。
    expect(args[0]).toMatch(/claude\.exe$/i);
    expect(args[0]).not.toMatch(/cmd(\.exe)?$/i);
    expect(args[1]).toEqual(expect.arrayContaining(["--tools=", "--strict-mcp-config", "--disable-slash-commands", "--safe-mode"]));
    expect(args[1]).not.toContain("--dangerously-skip-permissions");
  });

  it("can record cost metadata without keeping the consultation text", async () => {
    const { recordLocalOneShot } = await import("../cost/one-shot-recorder.js");
    const { runClaude } = await import("./claude-runner.js");
    vi.mocked(recordLocalOneShot).mockClear();
    await runClaude("チーム内の会話", { conversationOnly: true, recordPrompt: false });
    expect(recordLocalOneShot).toHaveBeenCalledWith(expect.objectContaining({ status: "ok", prompt: "" }));
  });

  it("最初の候補が存在すればそれを使い、以後は access を呼び直さない", async () => {
    accessMock.mockImplementation(async (path: string) => {
      if (path === "C:\\Program Files\\Git\\bin\\bash.exe") return;
      throw new Error("ENOENT");
    });
    const { runClaude } = await import("./claude-runner.js");

    await runClaude("hello");
    await runClaude("hello again");

    expect(accessMock).toHaveBeenCalledTimes(1);
    expect(accessMock).toHaveBeenCalledWith("C:\\Program Files\\Git\\bin\\bash.exe");
  });

  it("両候補とも無ければ null にメモ化し、以後も再探索しない", async () => {
    accessMock.mockImplementation(async () => {
      throw new Error("ENOENT");
    });
    const { runClaude } = await import("./claude-runner.js");

    await runClaude("hello");
    await runClaude("hello again");

    expect(accessMock).toHaveBeenCalledTimes(2); // 1 回目の探索で両候補を試す
  });

  it("CLAUDE_CODE_GIT_BASH_PATH が既に env にあれば access を呼ばない", async () => {
    process.env.CLAUDE_CODE_GIT_BASH_PATH = "C:\\custom\\bash.exe";
    try {
      const { runClaude } = await import("./claude-runner.js");
      await runClaude("hello");
      expect(accessMock).not.toHaveBeenCalled();
    } finally {
      delete process.env.CLAUDE_CODE_GIT_BASH_PATH;
    }
  });
});
