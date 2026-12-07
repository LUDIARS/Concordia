import { existsSync, readFileSync, utimesSync } from "node:fs";
import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDir } from "../../../tests/helpers/db.js";
import { launchDelegationProcess } from "../../delegation/launcher.js";
import { interactiveSpawnEnvironment } from "../interactive-spawn-env.js";
import { _resetPendingDelegationSpawns, claimPendingDelegationSpawn } from "../pending-delegation-spawns.js";
import { _resetPendingRelictor, recordPendingRelictor } from "../pending-relictor.js";
import { buildSessionSpawnEnvironment, type SpawnRequest, type SpawnResult } from "../spawner.js";
import { buildSuccessorBrief } from "../succession/successor-brief.js";
import { launchArgumentEnv, LICTOR_INITIAL_PROMPT_FILE_ENV } from "./launch-argument.js";
import { createLaunchBriefFiles, LAUNCH_BRIEF_FILE_STALE_MS } from "./prompt-file.js";
import { createSuccessorSpawn, takeStagedLaunchBrief } from "./successor-spawn.js";

const OK: SpawnResult = { ok: true, pid: 1, command: ["wt.exe"] };

beforeEach(() => {
  _resetPendingRelictor();
  _resetPendingDelegationSpawns();
});

describe("起動引数で渡す依頼文の env", () => {
  it("claude だけに付ける", () => {
    expect(launchArgumentEnv("claude", "/tmp/a.md")).toEqual({ [LICTOR_INITIAL_PROMPT_FILE_ENV]: "/tmp/a.md" });
    expect(launchArgumentEnv("codex", "/tmp/a.md")).toEqual({});
    expect(launchArgumentEnv("claude", null)).toEqual({});
  });

  it("初回指示ファイルを持つ対話起動は同じファイルを引数でも渡し、 閉じ込めた起動には付けない", () => {
    expect(interactiveSpawnEnvironment("claude", "/tmp/p.md")).toEqual({
      CONCORDIA_DELEGATION_PROMPT_FILE: "/tmp/p.md",
      LICTOR_INITIAL_PROMPT_FILE: "/tmp/p.md",
    });
    expect(interactiveSpawnEnvironment("claude", "/tmp/p.md", { launchArgument: false }))
      .toEqual({ CONCORDIA_DELEGATION_PROMPT_FILE: "/tmp/p.md" });
  });

  it("spawn の env allowlist を通り、 Cc の環境に残った値は子へ引き継がない", () => {
    const inherited = { PATH: "x", lictor_initial_prompt_file: "/stale.md" };
    const withRequest = buildSessionSpawnEnvironment(
      { origin: "self", provider: "claude", env: { LICTOR_INITIAL_PROMPT_FILE: "/new.md" } }, inherited,
    );
    expect(withRequest.LICTOR_INITIAL_PROMPT_FILE).toBe("/new.md");
    expect(withRequest.lictor_initial_prompt_file).toBeUndefined();
    const without = buildSessionSpawnEnvironment({ origin: "self", provider: "claude" }, inherited);
    expect(without.LICTOR_INITIAL_PROMPT_FILE).toBeUndefined();
    expect(without.lictor_initial_prompt_file).toBeUndefined();
  });

  it("委託は初回指示ファイルを引数でも渡し、 未着の再送に使う全文の path を登録する", async () => {
    let request: SpawnRequest | null = null;
    await launchDelegationProcess({
      runId: "run-brief",
      definition: {
        template_id: "t", call_name: "c", title: "t", target_provider: "claude", model: null,
        prompt_template: "", input_schema: "[]", default_cwd: null, category: "employee",
      },
      invocation: { call_name: "c", args: {} },
      logicalProvider: "claude",
      spawnProvider: "claude",
      spawnArgs: [],
      effectiveModel: null,
      effectiveOptions: {},
      cwd: "/workspace/Concordia",
      branch: null,
      promptPath: "/prompts/run-brief.md",
      startupInjectText: "第 1 段の本文",
      spawner: (req) => { request = req; return { ok: true, pid: 1, command: [] }; },
    });
    expect(request!.env?.LICTOR_INITIAL_PROMPT_FILE).toBe("/prompts/run-brief.md");
    expect(claimPendingDelegationSpawn("/workspace/Concordia", Date.now(), "run-brief")?.promptFilePath)
      .toBe("/prompts/run-brief.md");
  });
});

describe("依頼文の一時ファイル", () => {
  it("書いて消せる。 子が登録せず残った古いファイルは次の書き込みで消す", async () => {
    const directory = makeTestDir("launch-brief-");
    let now = Date.now();
    const files = createLaunchBriefFiles({ directory, now: () => now });
    const old = await files.write("古い依頼");
    expect(readFileSync(old, "utf8")).toBe("古い依頼");
    const past = new Date(now - LAUNCH_BRIEF_FILE_STALE_MS - 60_000);
    utimesSync(old, past, past);
    now = Date.now();
    const fresh = await files.write("新しい依頼");
    expect(existsSync(old)).toBe(false);
    expect(existsSync(fresh)).toBe(true);
    await files.remove(fresh);
    await files.remove(fresh);
    expect(existsSync(fresh)).toBe(false);
  });
});

describe("後継セッションの起動", () => {
  const setup = (spawn: (request: SpawnRequest) => Promise<SpawnResult>) => {
    const files = createLaunchBriefFiles({ directory: makeTestDir("launch-brief-") });
    const requests: SpawnRequest[] = [];
    const warnings: string[] = [];
    const successorSpawn = createSuccessorSpawn({
      files,
      warn: (message) => warnings.push(message),
      spawn: (request) => { requests.push(request); return spawn(request); },
    });
    return { successorSpawn, requests, warnings, files };
  };

  it.each(["repo-agent", "handover", "relictor"] as const)(
    "%s は inject と同じ文をファイルに書いて env を付け、 子の登録で引き取れる",
    async (kind) => {
      recordPendingRelictor({ cwd: "/workspace/Concordia", spawnId: `spawn-${kind}`, handoff: "## 依頼文\nA を直す", kind });
      const h = setup(async () => OK);
      await h.successorSpawn({ origin: "self", provider: "claude", cwd: "/workspace/Concordia", spawnId: `spawn-${kind}` });
      const path = h.requests[0]!.env!.LICTOR_INITIAL_PROMPT_FILE!;
      expect(readFileSync(path, "utf8")).toBe(buildSuccessorBrief(kind, "## 依頼文\nA を直す").text);
      expect(takeStagedLaunchBrief(`spawn-${kind}`)).toBe(path);
      expect(takeStagedLaunchBrief(`spawn-${kind}`)).toBeNull();
    },
  );

  it("起動に失敗したらファイルを消す", async () => {
    recordPendingRelictor({ cwd: "/workspace/Concordia", spawnId: "spawn-fail", handoff: "h" });
    const h = setup(async () => ({ ok: false, error: "boom" }));
    await h.successorSpawn({ origin: "self", provider: "claude", cwd: "/workspace/Concordia", spawnId: "spawn-fail" });
    expect(existsSync(h.requests[0]!.env!.LICTOR_INITIAL_PROMPT_FILE!)).toBe(false);
    expect(takeStagedLaunchBrief("spawn-fail")).toBeNull();
  });

  it("claude 以外と依頼の無い起動はそのまま起動する", async () => {
    recordPendingRelictor({ cwd: "/workspace/Concordia", spawnId: "spawn-codex", handoff: "h" });
    const h = setup(async () => OK);
    await h.successorSpawn({ origin: "self", provider: "codex", cwd: "/workspace/Concordia", spawnId: "spawn-codex" });
    await h.successorSpawn({ origin: "self", provider: "claude", cwd: "/workspace/Concordia", spawnId: "unknown" });
    expect(h.requests.map((request) => request.env)).toEqual([undefined, undefined]);
  });

  it("ファイルを書けなくても inject の経路で起動する", async () => {
    recordPendingRelictor({ cwd: "/workspace/Concordia", spawnId: "spawn-io", handoff: "h" });
    const requests: SpawnRequest[] = [];
    const warnings: string[] = [];
    const successorSpawn = createSuccessorSpawn({
      files: { write: async () => { throw new Error("disk full"); }, remove: async () => undefined },
      warn: (message) => warnings.push(message),
      spawn: async (request) => { requests.push(request); return OK; },
    });
    expect(await successorSpawn({ origin: "self", provider: "claude", spawnId: "spawn-io" })).toEqual(OK);
    expect(requests[0]!.env).toBeUndefined();
    expect(warnings).toHaveLength(1);
  });
});
