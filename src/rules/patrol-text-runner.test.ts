import { beforeEach, describe, expect, it, vi } from "vitest";
import { collectForumModelUsage } from "../delegation/forum-model-usage.js";
import { runClaude } from "./claude-runner.js";
import { runPatrolCodex } from "./patrol-codex-runner.js";
import { runPatrolText } from "./patrol-text-runner.js";
import { separateAccountKeyPresence } from "./separate-account-key.js";

vi.mock("../delegation/forum-model-usage.js", () => ({ collectForumModelUsage: vi.fn() }));
vi.mock("./claude-runner.js", () => ({ runClaude: vi.fn() }));
vi.mock("./patrol-codex-runner.js", () => ({ runPatrolCodex: vi.fn() }));
vi.mock("./separate-account-key.js", () => ({ separateAccountKeyPresence: vi.fn() }));
const opts = { model: "haiku", timeoutMs: 30_000, conversationOnly: true as const };
const result = { ok: true, stdout: "本文", stderr: "" };
beforeEach(() => {
  vi.clearAllMocks();
  vi.mocked(runPatrolCodex).mockResolvedValue(result);
  vi.mocked(runClaude).mockResolvedValue({ ...result, exit_code: 0, duration_ms: 1 });
});
describe("patrol provider dispatch (別アカウントのキーで決め、個人契約の残量は読まない)", () => {
  it("Anthropic のキーがあれば Haiku で生成し、個人契約の使用率を読まない", async () => {
    vi.mocked(separateAccountKeyPresence).mockReturnValue({ anthropic: true, openai: true });
    await runPatrolText("prompt", opts);
    expect(runClaude).toHaveBeenCalledWith("prompt", opts);
    expect(runPatrolCodex).not.toHaveBeenCalled();
    expect(collectForumModelUsage).not.toHaveBeenCalled();
  });
  it("OpenAI のキーだけなら Luna で生成する", async () => {
    vi.mocked(separateAccountKeyPresence).mockReturnValue({ anthropic: false, openai: true });
    expect(await runPatrolText("prompt", opts)).toEqual(result);
    expect(runPatrolCodex).toHaveBeenCalledWith("prompt", 30_000);
    expect(runClaude).not.toHaveBeenCalled();
    expect(collectForumModelUsage).not.toHaveBeenCalled();
  });
  it("どちらのキーも無ければ runClaude に渡し、別アカウント未設定の失敗をそのまま返す (個人ログインへ落とさない)", async () => {
    vi.mocked(separateAccountKeyPresence).mockReturnValue({ anthropic: false, openai: false });
    vi.mocked(runClaude).mockResolvedValue({ ok: false, stdout: "", stderr: "separate_account_unconfigured", exit_code: null, duration_ms: 0 });
    expect((await runPatrolText("prompt", opts)).ok).toBe(false);
    expect(runPatrolCodex).not.toHaveBeenCalled();
    expect(collectForumModelUsage).not.toHaveBeenCalled();
  });
});
