import { EventEmitter } from "node:events";
import { join } from "node:path";
// vitest.config.ts は isolate:false なので module registry がファイル間で共有される。
// 先に別ファイルが本物の依存で読んだ実装が残っていると、この file の vi.mock が効かず
// 本物の使用量取得や CLI 起動が走る (全体実行でだけ落ちる)。各テストで resetModules して
// import し直し、この file の mock 実体だけを見るようにする (context-report.test.ts と同じ形)。
import { beforeEach, describe, expect, it, vi } from "vitest";

vi.mock("node:fs/promises", () => ({
  mkdtemp: vi.fn(async () => "C:/temp/patrol-owned"),
  readFile: vi.fn(async () => "名前: 月野 語\n本文"),
  stat: vi.fn(async () => ({ size: 30 })), rm: vi.fn(async () => undefined), mkdir: vi.fn(async () => undefined),
}));
vi.mock("../model-catalog/codex-command.js", () => ({
  resolveCodexModelCommand: vi.fn(async () => ({ executable: "codex.exe", prefixArgs: [] })),
}));
vi.mock("../cost/one-shot-recorder.js", () => ({ recordLocalOneShot: vi.fn() }));
vi.mock("@ludiars/one-shot", () => ({ resolveModel: vi.fn(() => "gpt-6-luna") }));
vi.mock("./separate-account-spawn.js", () => ({ execFileSeparateAccountOneShot: vi.fn() }));
// 別アカウントのキー。 テスト用の仮の値で、 実在のキーではない。
vi.mock("./separate-account-key.js", () => ({ separateAccountOpenAiKey: vi.fn(() => "test-openai-key") }));
// 組織キー予算の口 (テストごとに決める。 既定は通す)。 Codex の見積もりは null なので、 本物の口では予約が通らない。
const budgetState = vi.hoisted(() => ({ refuse: null as string | null, begins: [] as unknown[], settles: [] as unknown[] }));
vi.mock("./org-key-one-shot-budget-slot.js", () => ({
  orgKeyOneShotBudget: () => ({
    begin: async (input: unknown) => {
      budgetState.begins.push(input);
      if (budgetState.refuse) return { ok: false, reason: budgetState.refuse, message: `org_key_budget_refused: ${budgetState.refuse}: test` };
      return { ok: true, ticket: { reservationId: "r1", settle: async (settle: unknown) => { budgetState.settles.push(settle); } } };
    },
  }),
}));
let execFileOneShot: typeof import("./separate-account-spawn.js")["execFileSeparateAccountOneShot"];
let separateAccountOpenAiKey: typeof import("./separate-account-key.js")["separateAccountOpenAiKey"];
let readFile: typeof import("node:fs/promises")["readFile"];
let rm: typeof import("node:fs/promises")["rm"];
let stat: typeof import("node:fs/promises")["stat"];
let patrolCodexArgs: typeof import("./patrol-codex-runner.js")["patrolCodexArgs"];
let runPatrolCodex: typeof import("./patrol-codex-runner.js")["runPatrolCodex"];
let runTextCodex: typeof import("./patrol-codex-runner.js")["runTextCodex"];
let recordLocalOneShot: typeof import("../cost/one-shot-recorder.js")["recordLocalOneShot"];
beforeEach(async () => {
  vi.resetModules();
  ({ execFileSeparateAccountOneShot: execFileOneShot } = await import("./separate-account-spawn.js"));
  ({ separateAccountOpenAiKey } = await import("./separate-account-key.js"));
  ({ readFile, rm, stat } = await import("node:fs/promises"));
  ({ patrolCodexArgs, runPatrolCodex, runTextCodex } = await import("./patrol-codex-runner.js"));
  ({ recordLocalOneShot } = await import("../cost/one-shot-recorder.js"));
  vi.clearAllMocks();
  Object.assign(budgetState, { refuse: null, begins: [], settles: [] });
  vi.mocked(separateAccountOpenAiKey).mockReturnValue("test-openai-key");
  vi.mocked(stat).mockResolvedValue({ size: 30 } as Awaited<ReturnType<typeof stat>>);
  vi.mocked(execFileOneShot).mockImplementation(((_file: unknown, _args: unknown, _opts: unknown,
    cb: (err: Error | null, stdout: string, stderr: string) => void) => {
    queueMicrotask(() => cb(null, "diagnostic output is not the answer", ""));
    return { stdin: Object.assign(new EventEmitter(), { end: vi.fn() }), kill: vi.fn() };
  }) as unknown as typeof execFileOneShot);
});
it("runs and records the selected model with cancellation while retaining tool restrictions", async () => {
  const controller = new AbortController();
  await runTextCodex("summary", { model: "gpt-6-sol", timeoutMs: 1000, signal: controller.signal, purpose: "available-text" });
  expect(execFileOneShot).toHaveBeenCalledWith(expect.anything(), expect.arrayContaining(["gpt-6-sol", "shell_tool", "mcp_servers={}"]), expect.objectContaining({ signal: controller.signal }), expect.any(Function));
  expect(recordLocalOneShot).toHaveBeenCalledWith(expect.objectContaining({ model: "gpt-6-sol", provider: "codex" }));
});
describe("patrol Codex isolation and output ownership", () => {
  it("uses Luna/high, disables tools and reads only the final answer file", async () => {
    expect(await runPatrolCodex("素材", 30_000)).toMatchObject({ ok: true, stdout: "名前: 月野 語\n本文" });
    const args = vi.mocked(execFileOneShot).mock.calls[0]![1];
    const base = patrolCodexArgs("gpt-6-luna", join("C:/temp/patrol-owned", "answer.txt"));
    // 別アカウントでは exec の直後に資格情報をファイルだけで扱わせる指定が入る。
    expect(args).toEqual([base[0], "-c", 'cli_auth_credentials_store="file"', ...base.slice(1)]);
    expect(args).toEqual(expect.arrayContaining(['model_reasoning_effort="high"', "shell_tool", "plugins", "mcp_servers={}"]));
    expect(rm).toHaveBeenCalledWith("C:/temp/patrol-owned", { recursive: true, force: true });
  });
  it("rejects oversized final output and still removes its temporary directory", async () => {
    vi.mocked(stat).mockResolvedValue({ size: 16001 } as Awaited<ReturnType<typeof stat>>);
    expect(await runPatrolCodex("素材", 30_000)).toMatchObject({ ok: false, stderr: "patrol_output_limit" });
    expect(readFile).not.toHaveBeenCalled();
    expect(rm).toHaveBeenCalledTimes(1);
  });
  it("preserves CLI failures without reading stale output", async () => {
    vi.mocked(execFileOneShot).mockImplementation(((_f: unknown, _a: unknown, _o: unknown,
      cb: (err: Error, stdout: string, stderr: string) => void) => {
      queueMicrotask(() => cb(new Error("timeout"), "", "timeout"));
      return { stdin: Object.assign(new EventEmitter(), { end: vi.fn() }), kill: vi.fn() };
    }) as unknown as typeof execFileOneShot);
    expect(await runPatrolCodex("素材", 30_000)).toMatchObject({ ok: false, stderr: "timeout" });
    expect(readFile).not.toHaveBeenCalled();
    expect(rm).toHaveBeenCalledTimes(1);
  });
});
describe("separate account (organization API key) for Codex one-shots", () => {
  it("passes the key only as CODEX_API_KEY with a fresh CODEX_HOME, never the parent's login or Concordia's env name", async () => {
    const saved = { ...process.env };
    process.env.CODEX_HOME = "C:/Users/someone/.codex";
    process.env.OPENAI_API_KEY = "parent-openai-key";
    try {
      await runPatrolCodex("素材", 30_000);
    } finally {
      process.env = saved;
    }
    const opts = vi.mocked(execFileOneShot).mock.calls[0]![2] as { env: NodeJS.ProcessEnv };
    expect(opts.env.CODEX_API_KEY).toBe("test-openai-key");
    expect(opts.env.CODEX_HOME).toBe(join("C:/temp/patrol-owned", "codex-home"));
    expect(opts.env.OPENAI_API_KEY).toBeUndefined();
    expect(opts.env.CONCORDIA_OPENAI_API_KEY).toBeUndefined();
  });
  it("does not launch without the key and says why (fail-closed)", async () => {
    vi.mocked(separateAccountOpenAiKey).mockReturnValue(null);
    const result = await runPatrolCodex("素材", 30_000);
    expect(result.ok).toBe(false);
    expect(result.stderr).toMatch(/^separate_account_unconfigured/);
    expect(result.stderr).toContain("CONCORDIA_OPENAI_API_KEY");
    expect(result.separateAccountUnconfigured).toBe(true);
    expect(execFileOneShot).not.toHaveBeenCalled();
    expect(recordLocalOneShot).toHaveBeenCalledWith(expect.objectContaining({
      status: "error", metadata_json: expect.stringContaining("separate_account_unconfigured"),
    }));
    expect(rm).toHaveBeenCalledTimes(1);
  });
  it("redacts the key and sk- echoes from the CLI's 401 message and the ledger", async () => {
    vi.mocked(execFileOneShot).mockImplementation(((_f: unknown, _a: unknown, _o: unknown,
      cb: (err: Error, stdout: string, stderr: string) => void) => {
      queueMicrotask(() => cb(new Error("exit 1"), "", "401 Unauthorized: Incorrect API key provided: sk-inval***test (test-openai-key)"));
      return { stdin: Object.assign(new EventEmitter(), { end: vi.fn() }), kill: vi.fn() };
    }) as unknown as typeof execFileOneShot);
    const result = await runPatrolCodex("材料 test-openai-key", 30_000);
    const serialized = JSON.stringify([result, vi.mocked(recordLocalOneShot).mock.calls]);
    expect(result.ok).toBe(false);
    expect(serialized).not.toContain("test-openai-key");
    expect(serialized).not.toContain("sk-inval");
    expect(result.stderr).toContain("401 Unauthorized");
  });
});

describe("organization key budget for Codex one-shots (F18 B5)", () => {
  it("asks the budget on the Cc-self caller with no estimate, and does not launch when it is refused", async () => {
    budgetState.refuse = "uncountable";
    const result = await runTextCodex("summary", { model: "gpt-6-sol", timeoutMs: 1000, purpose: "available-text" });
    expect(budgetState.begins[0]).toMatchObject({ caller: { kind: "cc-self", purpose: "available-text" }, vendor: "openai", estimate: null });
    expect(execFileOneShot).not.toHaveBeenCalled();
    expect(result).toMatchObject({ ok: false, orgKeyBudgetRefused: true });
    expect(result.stderr).toMatch(/^org_key_budget_refused/);
  });

  it("settles a launched run as estimated (Codex usage is not read)", async () => {
    await runTextCodex("summary", { model: "gpt-6-sol", timeoutMs: 1000, purpose: "available-text" });
    expect(budgetState.settles).toEqual([{ model: "gpt-6-sol", usage: null }]);
  });
});
