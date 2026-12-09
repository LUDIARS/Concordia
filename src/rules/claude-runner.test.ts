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

// 別アカウントのキー。 テスト用の仮の値で、 実在のキーではない。
const separateAccountKey = vi.fn<() => string | null>(() => "test-anthropic-key");
vi.mock("./separate-account-key.js", () => ({ separateAccountAnthropicKey: () => separateAccountKey() }));

// 起動ごとの設定フォルダ (node:fs/promises はこのファイルで access だけに差し替えているので、 ここも差し替える)。
const disposeConfigDir = vi.fn(async () => undefined);
vi.mock("./separate-account-config-dir.js", () => ({
  createSeparateAccountConfigDir: async () => ({ path: "C:/tmp/cc-oneshot-claude-test", dispose: disposeConfigDir }),
}));

// 子プロセスの出力 (テストごとに差し替える)。
const childOutput = { stdout: "", stderr: "", code: 0 };

vi.mock("./separate-account-spawn.js", () => ({
  spawnSeparateAccountOneShot: vi.fn(() => {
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
      if (childOutput.stdout) emitter.stdout.write(childOutput.stdout);
      if (childOutput.stderr) emitter.stderr.write(childOutput.stderr);
      emitter.stdout.end();
      emitter.stderr.end();
      setTimeout(() => listeners.close?.forEach((cb) => cb(childOutput.code)), 0);
    });
    return emitter;
  }),
}));

vi.mock("../cost/one-shot-recorder.js", () => ({
  recordLocalOneShot: vi.fn(),
}));

// 組織キー予算の口 (テストごとに決める。 既定は通す)。 本物の予約・精算は org-budget/org-key-one-shot-budget.test.ts で確かめる。
const budgetState = vi.hoisted(() => ({
  refuse: null as string | null,
  begins: [] as unknown[],
  settles: [] as unknown[],
}));
vi.mock("./org-key-one-shot-budget-slot.js", () => ({
  orgKeyOneShotBudget: () => ({
    begin: async (input: unknown) => {
      budgetState.begins.push(input);
      if (budgetState.refuse) return { ok: false, reason: budgetState.refuse, message: `org_key_budget_refused: ${budgetState.refuse}: test` };
      return { ok: true, ticket: { reservationId: "r1", settle: async (settle: unknown) => { budgetState.settles.push(settle); } } };
    },
  }),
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
    separateAccountKey.mockReset();
    separateAccountKey.mockReturnValue("test-anthropic-key");
    Object.defineProperty(process, "platform", { value: "win32" });
  });

  afterEach(() => {
    Object.defineProperty(process, "platform", { value: originalPlatform });
  });

  it("records the same resolved model that is sent to the shared launcher", async () => {
    const { spawnSeparateAccountOneShot: spawnOneShot } = await import("./separate-account-spawn.js");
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
    const { spawnSeparateAccountOneShot: spawn } = await import("./separate-account-spawn.js");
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

describe("separate account (organization API key) for runClaude", () => {
  beforeEach(() => {
    vi.resetModules();
    separateAccountKey.mockReset();
    separateAccountKey.mockReturnValue("test-anthropic-key");
    disposeConfigDir.mockClear();
    Object.assign(childOutput, { stdout: "", stderr: "", code: 0 });
  });

  it("launches with a Concordia-owned config dir, no setting sources, pinned settings and env scrub, then removes the dir", async () => {
    const { spawnSeparateAccountOneShot: spawn } = await import("./separate-account-spawn.js");
    vi.mocked(spawn).mockClear();
    const { runClaude } = await import("./claude-runner.js");
    await runClaude("hello", { conversationOnly: true });
    const [, args, opts] = vi.mocked(spawn).mock.calls[0]! as unknown as [string, string[], { env: NodeJS.ProcessEnv }];
    expect(args).toEqual(expect.arrayContaining(["--bare", "--safe-mode", "--no-session-persistence", "--settings"]));
    expect(args[args.indexOf("--setting-sources") + 1]).toBe("");
    expect(opts.env.CLAUDE_CONFIG_DIR).toBe("C:/tmp/cc-oneshot-claude-test");
    expect(opts.env.CLAUDE_CODE_SUBPROCESS_ENV_SCRUB).toBe("1");
    expect(disposeConfigDir).toHaveBeenCalledTimes(1);
  });

  it("never returns or records the key: output, errors and the ledger prompt are redacted", async () => {
    childOutput.stdout = "echo test-anthropic-key and sk-ant-invalid-test";
    childOutput.stderr = "Invalid API key: test-anthropic-key";
    childOutput.code = 1;
    const { recordLocalOneShot } = await import("../cost/one-shot-recorder.js");
    vi.mocked(recordLocalOneShot).mockClear();
    const { runClaude } = await import("./claude-runner.js");
    const result = await runClaude("prompt with test-anthropic-key inside");
    const serialized = JSON.stringify([result, vi.mocked(recordLocalOneShot).mock.calls]);
    expect(result.ok).toBe(false);
    expect(serialized).not.toContain("test-anthropic-key");
    expect(serialized).not.toContain("sk-ant-invalid-test");
    expect(serialized).toContain("[redacted]");
  });

  it("launches with --bare and passes the key only as ANTHROPIC_API_KEY, never OAuth or the parent's key", async () => {
    const { spawnSeparateAccountOneShot: spawn } = await import("./separate-account-spawn.js");
    vi.mocked(spawn).mockClear();
    const saved = { ...process.env };
    process.env.CLAUDE_CODE_OAUTH_TOKEN = "personal-oauth-token";
    process.env.ANTHROPIC_API_KEY = "parent-key";
    try {
      const { runClaude } = await import("./claude-runner.js");
      expect((await runClaude("hello", { conversationOnly: true })).ok).toBe(true);
    } finally {
      process.env = saved;
    }
    const [, args, opts] = vi.mocked(spawn).mock.calls[0]! as unknown as [string, string[], { env: NodeJS.ProcessEnv }];
    expect(args[args.indexOf("-p") + 1]).toBe("--bare");
    expect(opts.env.ANTHROPIC_API_KEY).toBe("test-anthropic-key");
    expect(opts.env.CLAUDE_CODE_OAUTH_TOKEN).toBeUndefined();
    expect(opts.env.CONCORDIA_ANTHROPIC_API_KEY).toBeUndefined();
  });

  it("does not launch without the key, records no key, and explains the stop (fail-closed)", async () => {
    separateAccountKey.mockReturnValue(null);
    const { spawnSeparateAccountOneShot: spawn } = await import("./separate-account-spawn.js");
    const { recordLocalOneShot } = await import("../cost/one-shot-recorder.js");
    vi.mocked(spawn).mockClear();
    vi.mocked(recordLocalOneShot).mockClear();
    const { runClaude } = await import("./claude-runner.js");
    const result = await runClaude("hello");
    expect(spawn).not.toHaveBeenCalled();
    expect(result).toMatchObject({ ok: false, separateAccountUnconfigured: true, exit_code: null });
    expect(result.stderr).toMatch(/^separate_account_unconfigured/);
    expect(result.stderr).toContain("CONCORDIA_ANTHROPIC_API_KEY");
    expect(recordLocalOneShot).toHaveBeenCalledWith(expect.objectContaining({ status: "error" }));
  });
});

describe("organization key budget for runClaude (F18 B5)", () => {
  beforeEach(() => {
    vi.resetModules();
    separateAccountKey.mockReset();
    separateAccountKey.mockReturnValue("test-anthropic-key");
    Object.assign(childOutput, { stdout: "", stderr: "", code: 0 });
    Object.assign(budgetState, { refuse: null, begins: [], settles: [] });
  });

  it("reserves on the Cc-self caller before launching, caps the CLI, and settles with the result usage", async () => {
    childOutput.stdout = JSON.stringify({
      type: "result", subtype: "success", is_error: false, result: "答え",
      usage: { server_tool_use: { web_fetch_requests: 0 } },
      modelUsage: { "claude-sonnet-5": { inputTokens: 10, outputTokens: 5, cacheReadInputTokens: 0, cacheCreationInputTokens: 0, webSearchRequests: 0 } },
    });
    const { spawnSeparateAccountOneShot: spawn } = await import("./separate-account-spawn.js");
    vi.mocked(spawn).mockClear();
    const { runClaude } = await import("./claude-runner.js");
    const result = await runClaude("hello", { model: "sonnet", conversationOnly: true, purpose: "title" });
    expect(result).toMatchObject({ ok: true, stdout: "答え" });
    expect(budgetState.begins[0]).toMatchObject({ caller: { kind: "cc-self", purpose: "title" }, vendor: "anthropic", estimate: { turns: 1 } });
    const [, args, opts] = vi.mocked(spawn).mock.calls[0]! as unknown as [string, string[], { env: NodeJS.ProcessEnv }];
    expect(args[args.indexOf("--output-format") + 1]).toBe("json");
    expect(Number(args[args.indexOf("--max-budget-usd") + 1])).toBeGreaterThan(0);
    expect(args).not.toContain("--disallowedTools");
    expect(opts.env.CLAUDE_CODE_MAX_OUTPUT_TOKENS).toBe("16000");
    expect(budgetState.settles).toEqual([{ model: "claude-sonnet-5", usage: expect.objectContaining({ inputTokens: 10, outputTokens: 5 }) }]);
  });

  it("does not launch when the budget refuses, and says so without amounts", async () => {
    budgetState.refuse = "required_limit_missing";
    const { spawnSeparateAccountOneShot: spawn } = await import("./separate-account-spawn.js");
    vi.mocked(spawn).mockClear();
    const { runClaude } = await import("./claude-runner.js");
    const result = await runClaude("hello", { conversationOnly: true });
    expect(spawn).not.toHaveBeenCalled();
    expect(result).toMatchObject({ ok: false, orgKeyBudgetRefused: true, exit_code: null });
    expect(result.stderr).toMatch(/^org_key_budget_refused/);
  });

  it("tool-using calls get the agentic budget, no parallel sub-agents, and settle as estimated when the output has no result", async () => {
    childOutput.stdout = "not json";
    const { spawnSeparateAccountOneShot: spawn } = await import("./separate-account-spawn.js");
    vi.mocked(spawn).mockClear();
    const { runClaude } = await import("./claude-runner.js");
    await runClaude("hello", { model: "haiku", maxBudgetUsd: 0.5 });
    const [, args, opts] = vi.mocked(spawn).mock.calls[0]! as unknown as [string, string[], { env: NodeJS.ProcessEnv }];
    expect(args[args.indexOf("--max-budget-usd") + 1]).toBe("0.500000");
    expect(args[args.indexOf("--disallowedTools") + 1]).toBe("Agent,Task");
    expect(opts.env.CLAUDE_CODE_MAX_OUTPUT_TOKENS).toBe("32000");
    expect(budgetState.settles).toEqual([{ model: expect.stringMatching(/^claude-haiku/), usage: null }]);
  });
});
