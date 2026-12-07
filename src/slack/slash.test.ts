import { describe, it, expect, vi, afterEach } from "vitest";
import { parseSlashCommand } from "./render.js";
import {
  formatStat,
  formatHelp,
  invokeDelegation,
  runSlackSlash,
  spawnSession,
  subFromCoCommand,
} from "./slash.js";

const authorizedDeps = {
  concordiaUrl: "http://127.0.0.1:1",
  actorUserId: "U-allowed",
  isLaunchUserAllowed: (userId: string) => userId === "U-allowed",
  isSessionEndUserAllowed: (userId: string) => userId === "U-allowed",
};

describe("runSlackSlash 早期バリデーション (ネットワーク前)", () => {
  const deps = authorizedDeps;
  it("spawn の不正 provider は fetch せずエラーメッセージ", async () => {
    const out = await runSlackSlash(deps, "spawn nope");
    expect(out).toContain("provider は");
  });
  it("end の短すぎる prefix は fetch せず案内", async () => {
    const out = await runSlackSlash(deps, "end ab");
    expect(out).toContain("先頭 4 桁以上");
  });
  it("help はヘルプを返す", async () => {
    expect(await runSlackSlash(deps, "")).toContain("/concordia stat");
    expect(await runSlackSlash(deps, "help")).toContain("/concordia spawn");
  });
});

describe("spawnSession (構造化入力 — slash と custom function 共通)", () => {
  afterEach(() => vi.restoreAllMocks());
  const deps = authorizedDeps;

  it.each([
    { actorUserId: undefined, label: "missing" },
    { actorUserId: "U-denied", label: "unauthorized" },
  ])("$label Slack user ID は fetch 前に拒否する", async ({ actorUserId }) => {
    const f = vi.spyOn(globalThis, "fetch");
    const out = await spawnSession({ ...deps, actorUserId }, "codex");
    expect(out).toContain("持ち主だけが行えます");
    expect(f).not.toHaveBeenCalled();
  });

  it("不正 provider は fetch せずエラーメッセージ", async () => {
    const f = vi.spyOn(globalThis, "fetch");
    const out = await spawnSession(deps, "nope");
    expect(out).toContain("provider は");
    expect(f).not.toHaveBeenCalled();
  });

  it("provider 未指定は claude 既定で POST し、 cwd を body に載せる", async () => {
    const f = vi.spyOn(globalThis, "fetch").mockResolvedValue(
      new Response(JSON.stringify({ pid: 4242 }), { status: 200 }),
    );
    const out = await spawnSession(deps, undefined, "E:/Document/Ars/Cernere");
    expect(out).toContain("✅ spawn 起動");
    expect(out).toContain("4242");
    const body = JSON.parse((f.mock.calls[0][1] as RequestInit).body as string);
    // 押した人を添え、Concordia が持ち主の判定で引き直す (spec/feature/personal-contract-auto-stop.md)。
    expect(body).toEqual({ provider: "claude", cwd: "E:/Document/Ars/Cernere", requester_slack_user_id: "U-allowed" });
  });

  it("空 cwd は body に載せない", async () => {
    const f = vi.spyOn(globalThis, "fetch").mockResolvedValue(
      new Response(JSON.stringify({ pid: 1 }), { status: 200 }),
    );
    await spawnSession(deps, "codex", "  ");
    const body = JSON.parse((f.mock.calls[0][1] as RequestInit).body as string);
    expect(body).toEqual({ provider: "codex", requester_slack_user_id: "U-allowed" });
  });
});

describe("invokeDelegation launch authorization", () => {
  afterEach(() => vi.restoreAllMocks());

  it("allows an exact allowlisted Slack user ID", async () => {
    const f = vi.spyOn(globalThis, "fetch").mockResolvedValue(
      new Response(JSON.stringify({ run: { status: "queued" }, spawn_pid: 99 }), { status: 200 }),
    );
    const out = await invokeDelegation(authorizedDeps, { call_name: "impl", args: {} });
    expect(out).toContain("✅ 委託起動");
    expect(f).toHaveBeenCalledOnce();
  });

  it("denies a non-allowlisted Slack user ID", async () => {
    const f = vi.spyOn(globalThis, "fetch");
    const out = await invokeDelegation(
      { ...authorizedDeps, actorUserId: "U-denied" },
      { call_name: "impl", args: {} },
    );
    expect(out).toContain("持ち主だけが行えます");
    expect(f).not.toHaveBeenCalled();
  });
});

describe("non-owner launch is forwarded to the owner", () => {
  afterEach(() => vi.restoreAllMocks());

  it("notifies the owner instead of spawning and tells the requester", async () => {
    const f = vi.spyOn(globalThis, "fetch");
    const notifyOwnerRequest = vi.fn(async () => true);
    const out = await spawnSession({ ...authorizedDeps, actorUserId: "U-other", notifyOwnerRequest }, "codex", "repo");
    expect(f).not.toHaveBeenCalled();
    expect(notifyOwnerRequest).toHaveBeenCalledWith({
      platform: "slack", requesterId: "U-other", action: "/concordia spawn による起動", detail: "codex repo",
    });
    expect(out).toContain("持ち主に依頼として伝えました");
  });

  it("does not claim to have told the owner when the notice was not delivered", async () => {
    const notifyOwnerRequest = vi.fn(async () => false);
    const out = await invokeDelegation(
      { ...authorizedDeps, actorUserId: "U-other", notifyOwnerRequest },
      { call_name: "impl", args: {}, extra_prompt: "直して" },
    );
    expect(notifyOwnerRequest).toHaveBeenCalledOnce();
    expect(out).toContain("持ち主に伝えられなかった");
  });
});

// `/concordia end` は Discord `/end-session` と同じ session_end capability を引く。
// ここが抜けると Slack 側からだけ誰でもセッションを落とせる (spec/feature/staff-roster.md §3)。
describe("runSlackSlash end-session authorization", () => {
  afterEach(() => vi.restoreAllMocks());

  it("denies end for a user without the session_end capability", async () => {
    const f = vi.spyOn(globalThis, "fetch");
    const out = await runSlackSlash({ ...authorizedDeps, actorUserId: "U-denied" }, "end ab12cd34");
    expect(out).toContain("持ち主だけが行えます");
    expect(f).not.toHaveBeenCalled();
  });

  it("denies end when no checker is injected (fail-closed)", async () => {
    const f = vi.spyOn(globalThis, "fetch");
    const { isSessionEndUserAllowed: _omitted, ...deps } = authorizedDeps;
    const out = await runSlackSlash(deps, "end ab12cd34");
    expect(out).toContain("持ち主だけが行えます");
    expect(f).not.toHaveBeenCalled();
  });
});

describe("subFromCoCommand", () => {
  it("/co-<sub> から sub を取り出す", () => {
    expect(subFromCoCommand("/co-stat")).toBe("stat");
    expect(subFromCoCommand("/co-prs")).toBe("prs");
    expect(subFromCoCommand("/co-spawn")).toBe("spawn");
    expect(subFromCoCommand("/co-STAT")).toBe("stat"); // sub は小文字化
  });
  it("/co- 始まりでなければ null", () => {
    expect(subFromCoCommand("/concordia")).toBeNull();
    expect(subFromCoCommand("/cospawn")).toBeNull();
    expect(subFromCoCommand("")).toBeNull();
    expect(subFromCoCommand(undefined)).toBeNull();
    expect(subFromCoCommand("/co-")).toBeNull();
  });
});

describe("parseSlashCommand", () => {
  it("空は help", () => {
    expect(parseSlashCommand("")).toEqual({ sub: "help", args: "" });
    expect(parseSlashCommand("   ")).toEqual({ sub: "help", args: "" });
  });
  it("単語のみ", () => {
    expect(parseSlashCommand("stat")).toEqual({ sub: "stat", args: "" });
    expect(parseSlashCommand("PRS")).toEqual({ sub: "prs", args: "" });
  });
  it("sub + args", () => {
    expect(parseSlashCommand("spawn claude E:/x")).toEqual({ sub: "spawn", args: "claude E:/x" });
  });
});

describe("formatStat", () => {
  it("空はメッセージ", () => {
    expect(formatStat([])).toContain("ありません");
  });
  it("session_id 8桁 + status + task を行にする", () => {
    const out = formatStat([
      { session_id: "abcdefgh1234", session: { status: "active", current_task: "やること" } },
      { session_id: "zzzz", session: { status: "lost", current_task: null, branch: "feat/x" } },
    ]);
    expect(out).toContain("abcdefgh");
    expect(out).toContain("active");
    expect(out).toContain("やること");
    expect(out).toContain("feat/x"); // task 無し → branch fallback
  });
});

describe("formatHelp", () => {
  it("stat / prs を案内", () => {
    const h = formatHelp();
    expect(h).toContain("/concordia stat");
    expect(h).toContain("/concordia prs");
  });
});
