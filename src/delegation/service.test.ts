import { describe, it, expect, beforeEach, afterEach, vi } from "vitest";
import { mkdirSync, mkdtempSync, rmSync, readFileSync, existsSync, writeFileSync } from "node:fs";
import { execFileSync } from "node:child_process";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { DelegationRepo } from "../db/delegation-repo.js";
import {
  DelegationService,
  renderTemplate,
  resolveDelegationSpawner,
  validateArgs,
  type DelegationDefinition,
} from "./service.js";
import { DelegationEffortBlackbox } from "./effort-blackbox.js";
import { spawnSession } from "../control/spawner.js";
import { ActioTeamSelectionError } from "../taskflow/actio-team-selection.js";
import { SEAL_FAILURE_ERROR } from "./seal-failure.js";

// The test creates and removes a real Git worktree. Keep a finite timeout, but
// do not make a busy Windows review worker fail a correct worktree operation.
const REAL_GIT_WORKTREE_TIMEOUT_MS = 120_000;

describe("resolveDelegationSpawner", () => {
  it("uses the normal Lictor session spawner for Codex Delegation by default", () => {
    expect(resolveDelegationSpawner()).toBe(spawnSession);
  });

  it("preserves an explicitly injected test spawner", () => {
    const injected = () => ({ ok: true as const, pid: 1, command: ["test"] });
    expect(resolveDelegationSpawner(injected)).toBe(injected);
  });
});

describe("renderTemplate", () => {
  it("substitutes ${var}", async () => {
    const r = renderTemplate("Hello ${name}!", { name: "World" }, [
      { name: "name", type: "string", required: true },
    ]);
    expect(r.rendered).toBe("Hello World!");
    expect(r.missing).toEqual([]);
  });

  it("uses ${var:default}", async () => {
    const r = renderTemplate("${greet:hi} ${who}", { who: "Ada" }, [
      { name: "greet", type: "string", required: false },
      { name: "who", type: "string", required: true },
    ]);
    expect(r.rendered).toBe("hi Ada");
  });

  it("reports missing required", async () => {
    const r = renderTemplate("${a} ${b}", {}, [
      { name: "a", type: "string", required: true },
      { name: "b", type: "string", required: true },
    ]);
    expect(r.missing.sort()).toEqual(["a", "b"]);
  });

  it("uses schema default when arg missing", async () => {
    const r = renderTemplate("${x}", {}, [
      { name: "x", type: "string", required: false, default: "fallback" },
    ]);
    expect(r.rendered).toBe("fallback");
  });

  it("flags unknown vars referenced in template", async () => {
    const r = renderTemplate("${known} ${unknown}", { known: "ok" }, [
      { name: "known", type: "string", required: true },
    ]);
    expect(r.unknown_vars).toEqual(["unknown"]);
  });

  it("treats empty string value as absent — renders to '' and includes in missing for required", async () => {
    const r = renderTemplate("${req}", { req: "" }, [
      { name: "req", type: "string", required: true },
    ]);
    // Empty string is treated the same as undefined — substitution renders to ""
    expect(r.rendered).toBe("");
    // And it's counted as missing for required args
    expect(r.missing).toContain("req");
  });

  it("falls back to inline default when value is empty string", async () => {
    const r = renderTemplate("${opt:default-val}", { opt: "" }, [
      { name: "opt", type: "string", required: false },
    ]);
    // Empty string triggers fallback syntax
    expect(r.rendered).toBe("default-val");
  });
});

describe("validateArgs", () => {
  it("accepts well-typed args", async () => {
    expect(
      validateArgs({ s: "x", n: 1, b: true }, [
        { name: "s", type: "string", required: true },
        { name: "n", type: "number", required: true },
        { name: "b", type: "boolean", required: true },
      ]),
    ).toEqual({ ok: true });
  });

  it("flags wrong types", async () => {
    const r = validateArgs({ n: "string-not-number" }, [
      { name: "n", type: "number", required: true },
    ]);
    expect(r.ok).toBe(false);
  });

  it("flags null value for required arg with no default as missing required", () => {
    const r = validateArgs({ x: null } as Record<string, unknown>, [
      { name: "x", type: "string", required: true },
    ]);
    expect(r.ok).toBe(false);
    if (r.ok) return;
    expect(r.errors[0]).toContain("missing required arg: x");
  });

  it("accepts null value for optional arg without error", () => {
    const r = validateArgs({ x: null } as Record<string, unknown>, [
      { name: "x", type: "string", required: false },
    ]);
    expect(r.ok).toBe(true);
  });

  it("accepts entirely missing optional arg", () => {
    const r = validateArgs({}, [{ name: "x", type: "string", required: false }]);
    expect(r.ok).toBe(true);
  });
});

describe("DelegationService.invoke", () => {
  let db: ReturnType<typeof makeTestDb>;
  let repo: DelegationRepo;
  let promptsDir: string;
  let svc: DelegationService;
  const spawnCalls: Array<unknown> = [];

  beforeEach(async () => {
    db = makeTestDb();
    repo = new DelegationRepo(testDbPort(db));
    promptsDir = mkdtempSync(join(tmpdir(), "deleg-test-"));
    spawnCalls.length = 0;
    svc = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: (req) => {
        spawnCalls.push(req);
        return { ok: true, pid: 999, command: ["wt.exe", "stub", req.provider] };
      },
    });
    await repo.createTemplate({
      call_name: "echo",
      title: "Echo",
      target_provider: "codex",
      prompt_template: "echo ${msg}",
      input_schema: [{ name: "msg", type: "string", required: true }],
    });
  });

  afterEach(() => {
    rmSync(promptsDir, { recursive: true, force: true });
  });

  it("writeAdHocPrompt writes the raw prompt to a file and returns its path", async () => {
    const path = await svc.writeAdHocPrompt("自由テキストの初回指示\n2行目");
    expect(path.startsWith(promptsDir)).toBe(true);
    expect(existsSync(path)).toBe(true);
    expect(readFileSync(path, "utf8")).toBe("自由テキストの初回指示\n2行目");
  });

  it("sends just the article request, URL and output path to Grok", async () => {
    const { plannedSeedTemplates } = await import("./seed.js");
    const template = plannedSeedTemplates().find(item => item.call_name === "grok-knowledge-article")!;
    await repo.createTemplate(template);
    const result = await svc.invoke({call_name: template.call_name, args: {url: "https://x.com/a/status/1", save_path: "articles/1.md"}});
    expect(result.ok).toBe(true);
    if (!result.ok) return;
    expect(readFileSync(result.prompt_file_path, "utf8")).toBe(template.prompt_template.replace("${url}", "https://x.com/a/status/1").replace("${save_path}", "articles/1.md"));
  });

  it("allocates Astra before spawn when an Opus quota is exhausted", async () => {
    await repo.createTemplate({ call_name: "astra", title: "Astra", target_provider: "codex",
      model: "gpt-6.2-astra", prompt_template: "${msg}", input_schema: [] });
    const quota = (used: number) => [{ used, reset: null }, { used, reset: null }];
    const service = new DelegationService({ refuseLaunch: () => null, repo, promptsDir,
      modelQuota: async () => ({ claude: quota(100), codex: quota(10) }),
      spawn: req => { spawnCalls.push(req); return { ok: true, pid: 999, command: ["stub"] }; },
    });
    const result = await service.invoke({ origin: "self", call_name: "echo", args: { msg: "continue" },
      overrides: { provider: "claude", model: "claude-opus-5-5" } });
    expect(result.ok).toBe(true);
    if (!result.ok) return;
    expect(result.run).toMatchObject({ target_provider: "codex", effective_model: "gpt-6.2-astra" });
    expect(spawnCalls).toHaveLength(1);
    expect(spawnCalls[0]).toMatchObject({ provider: "codex" });
  });

  it("持ち主本人の作業でない起動は、個人契約の残量で振り分けない (neco 決定 2026-12-06)", async () => {
    const modelQuota = vi.fn(async () => ({ claude: [{ used: 100, reset: null }], codex: [{ used: 10, reset: null }] }));
    const service = new DelegationService({ refuseLaunch: () => null, repo, promptsDir, modelQuota,
      spawn: req => { spawnCalls.push(req); return { ok: true, pid: 999, command: ["stub"] }; },
    });
    const result = await service.invoke({ origin: "self-automation", call_name: "echo", args: { msg: "continue" },
      overrides: { provider: "claude", model: "claude-opus-5-5" } });
    expect(result.ok).toBe(true);
    expect(modelQuota).not.toHaveBeenCalled();
    expect(spawnCalls[0]).toMatchObject({ provider: "claude", origin: "self-automation" });
  });

  it("refuseLaunch が断った起動は run を作らず spawn もしない。spawn:false (prompt だけ) は通す", async () => {
    const seen: Array<string | undefined> = [];
    const service = new DelegationService({ repo, promptsDir,
      refuseLaunch: (input) => { seen.push(input.origin); return input.origin === "self" ? null : "refused-for-test"; },
      spawn: req => { spawnCalls.push(req); return { ok: true, pid: 999, command: ["stub"] }; },
    });
    expect(await service.invoke({ origin: "other", call_name: "echo", args: { msg: "x" } }))
      .toEqual({ ok: false, error: "refused-for-test" });
    expect(await service.invoke({ call_name: "echo", args: { msg: "x" } }))
      .toEqual({ ok: false, error: "refused-for-test" });
    expect(spawnCalls).toHaveLength(0);
    expect(await repo.recentRuns(10)).toHaveLength(0);
    expect((await service.invoke({ origin: "other", call_name: "echo", args: { msg: "x" }, spawn: false })).ok).toBe(true);
    expect((await service.invoke({ origin: "self", call_name: "echo", args: { msg: "x" } })).ok).toBe(true);
    expect(spawnCalls).toHaveLength(1);
    expect(spawnCalls[0]).toMatchObject({ origin: "self" });
    expect(seen).toEqual(["other", undefined, "self"]);
  });

  it("refuses an unavailable tier before creating a process", async () => {
    const service = new DelegationService({ refuseLaunch: () => null, repo, promptsDir,
      modelQuota: async () => ({ claude: [], codex: [] }),
      spawn: req => { spawnCalls.push(req); return { ok: true, pid: 999, command: ["stub"] }; },
    });
    expect(await service.invoke({ origin: "self", call_name: "echo", args: { msg: "continue" }, model_tier: "ultra" }))
      .toMatchObject({ ok: false, error: "model_quota_unavailable:ultra" });
    expect(spawnCalls).toHaveLength(0);
  });

  it("keeps a codex template on the native codex spawner (2026-08-25 SDK 強制撤回)", async () => {
    const r = await svc.invoke({ call_name: "echo", args: { msg: "hi" } });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(r.rendered_prompt).toBe("echo hi");
    expect(existsSync(r.prompt_file_path)).toBe(true);
    const file = readFileSync(r.prompt_file_path, "utf8");
    expect(file).toContain("echo hi");
    expect(file).toContain("echo");
    expect(r.spawn_pid).toBe(999);
    expect(spawnCalls.length).toBe(1);
    expect((spawnCalls[0] as { provider?: string }).provider).toBe("codex");
    expect((spawnCalls[0] as { mode?: string }).mode).toBe("window");
  });

  it("明示された別リポ md を prompt に同梱し、絶対パスなしのラベルを run に記録する", async () => {
    const workspace = join(promptsDir, "workspace");
    const workRepo = join(workspace, "Concordia");
    const otherRepo = join(workspace, "Augur");
    mkdirSync(workRepo, { recursive: true });
    mkdirSync(join(otherRepo, "spec"), { recursive: true });
    const designPath = join(otherRepo, "spec", "design.md");
    writeFileSync(designPath, "# 外部設計\n\n契約を先に書く。", "utf8");
    const service = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: (req) => ({ ok: true, pid: 999, command: ["stub", req.provider] }),
      registeredRepos: () => [
        { project: "Concordia", repo_path: workRepo },
        { project: "Augur", repo_path: otherRepo },
      ],
      resolveRepoForPath: () => ({ project: "Concordia", repo_path: workRepo }),
    });

    const result = await service.invoke({
      call_name: "echo",
      args: { msg: "hi", design_path: designPath },
      cwd: workRepo,
    });

    expect(result.ok).toBe(true);
    if (!result.ok) return;
    expect(readFileSync(result.prompt_file_path, "utf8")).toContain("契約を先に書く。");
    expect((await repo.findRun(result.run.id))?.bundled_docs).toBe('["Augur:spec/design.md"]');
    expect((await repo.findRun(result.run.id))?.bundled_docs).not.toContain(workspace);
  });

  // 非対話 runner (codex-sdk = Satelles run) は 1 ターンで終了する。 段階注入時代は
  // ここが「第 2 段階が届かず commit ゼロで completed」 の沈黙故障だった。 1 通注入に
  // した今も、 タスク本文が初回 prompt file に載ることを引き続き守る。
  it("gives codex-sdk implementation delegations the full task prompt in the first inject", async () => {
    await repo.createTemplate({
      call_name: "satelles-impl",
      title: "Satelles implementation",
      target_provider: "codex-sdk",
      prompt_template: "Implement ${task}",
      input_schema: [{ name: "task", type: "string", required: true }],
    });

    const r = await svc.invoke({
      call_name: "satelles-impl",
      args: { task: "the complete feature" },
      cwd: "E:/repo",
      spawn: false,
    });

    if (!r.ok) throw new Error("expected ok");
    // 新規 run は常に非段階 (列は既存行の読み出しのためだけに残置)。
    expect(r.run.staged_injection).toBe(0);
    const file = readFileSync(r.prompt_file_path, "utf8");
    expect(file).toContain("Implement the complete feature");
    expect(file).not.toContain("## 第 1 段階: 調査ブリーフ");
    expect(file).not.toContain("/investigated");
  });

  it("extra_prompt: render 結果末尾に追記し、prompt file と rendered_prompt 両方に載る", async () => {
    const r = await svc.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      extra_prompt: "追加の指示だよ",
    });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(r.rendered_prompt).toContain("echo hi");
    expect(r.rendered_prompt).toContain("追加の初回指示");
    expect(r.rendered_prompt).toContain("追加の指示だよ");
    expect(readFileSync(r.prompt_file_path, "utf8")).toContain("追加の指示だよ");
  });

  it("extra_prompt 空文字は追記しない", async () => {
    const r = await svc.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      extra_prompt: "   ",
    });
    if (!r.ok) throw new Error("expected ok");
    expect(r.rendered_prompt).toBe("echo hi");
  });

  it("enforces team ownership before creating an organization-scoped run", async () => {
    const scoped = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => ({ ok: true, pid: 1, command: ["stub"] }),
      teamRules: (value) => value === "child-team"
        ? { id: value, team: "Child", rules: "", subsidiaryId: "sub-child" }
        : null,
    });

    const result = await scoped.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      subsidiary_id: "sub-other",
      options: { team: "child-team" },
    });

    expect(result).toEqual({ ok: false, error: "team is not owned by the requested organization" });
    expect(await repo.recentRuns()).toEqual([]);

    const accepted = await scoped.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      subsidiary_id: "sub-child",
      options: { team: "child-team" },
      spawn: false,
    });

    expect(accepted.ok).toBe(true);
    if (!accepted.ok) return;
    expect(accepted.run).toMatchObject({ subsidiary_id: "sub-child", team_id: "child-team" });
  });

  it("injectManual dep: kind 別マニュアルが prompt file の協調コンテキストに差し込まれる", async () => {
    const requestedKinds: string[] = [];
    const svcWithManual = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => ({ ok: true, pid: 1, command: ["stub"] }),
      injectManual: async (kind) => {
        requestedKinds.push(kind);
        return kind === "実装" ? "実装マニュアル本文 (worktree を生成してから作業)" : null;
      },
    });
    // call_name "echo" は review/design/test を含まない → 実装
    const r = await svcWithManual.invoke({ call_name: "echo", args: { msg: "hi" } });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(requestedKinds).toEqual(["実装"]);
    const file = readFileSync(r.prompt_file_path, "utf8");
    expect(file).toContain("## 作業マニュアル (kind: 実装)");
    expect(file).toContain("実装マニュアル本文 (worktree を生成してから作業)");
  });

  it("injectManual が null を返す kind ではマニュアル節を差し込まない", async () => {
    const svcWithManual = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => ({ ok: true, pid: 1, command: ["stub"] }),
      injectManual: async () => null,
    });
    const r = await svcWithManual.invoke({ call_name: "echo", args: { msg: "hi" } });
    if (!r.ok) throw new Error("expected ok");
    expect(readFileSync(r.prompt_file_path, "utf8")).not.toContain("## 作業マニュアル");
  });

  it("commandPatterns に render 済み task を渡して prompt file に注入する", async () => {
    const requestedTasks: string[] = [];
    const svcWithPatterns = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => ({ ok: true, pid: 1, command: ["stub"] }),
      commandPatterns: async (taskText) => {
        requestedTasks.push(taskText);
        return "## コマンドパターン (Genius)\n\n### 定型作業\n\ncommand";
      },
    });

    const r = await svcWithPatterns.invoke({ call_name: "echo", args: { msg: "hi" } });

    if (!r.ok) throw new Error("expected ok");
    expect(requestedTasks).toEqual(["echo hi"]);
    expect(readFileSync(r.prompt_file_path, "utf8")).toContain("### 定型作業\n\ncommand");
  });

  it("commandPatterns の失敗は委託を止めない", async () => {
    const svcWithPatterns = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => ({ ok: true, pid: 1, command: ["stub"] }),
      commandPatterns: async () => {
        throw new Error("Genius unavailable");
      },
    });

    const r = await svcWithPatterns.invoke({ call_name: "echo", args: { msg: "hi" } });

    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(readFileSync(r.prompt_file_path, "utf8")).not.toContain("## コマンドパターン (Genius)");
  });

  it("file name matches run.id", async () => {
    const r = await svc.invoke({ call_name: "echo", args: { msg: "x" } });
    if (!r.ok) throw new Error("expected ok");
    expect(r.prompt_file_path).toContain(r.run.id);
  });

  it("spawn=false: writes file, records run, does not spawn", async () => {
    const r = await svc.invoke({ call_name: "echo", args: { msg: "x" }, spawn: false });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(r.spawn_pid).toBeNull();
    expect(spawnCalls.length).toBe(0);
    expect(r.run.status).toBe("pending");
  });

  it("returns error for unknown call_name", async () => {
    const r = await svc.invoke({ call_name: "nope", args: {} });
    expect(r.ok).toBe(false);
  });

  it("returns error for missing required args", async () => {
    const r = await svc.invoke({ call_name: "echo", args: {} });
    expect(r.ok).toBe(false);
  });

  it("returns error for inactive template", async () => {
    await repo.createTemplate({
      call_name: "inactive-tpl",
      title: "Inactive",
      target_provider: "codex",
      prompt_template: "do ${x}",
      input_schema: [{ name: "x", type: "string", required: true }],
      is_active: false,
    });
    const r = await svc.invoke({ call_name: "inactive-tpl", args: { x: "ok" } });
    expect(r.ok).toBe(false);
    if (r.ok) return;
    expect(r.error).toContain("inactive");
  });

  it("passes a codex template model through the native codex lane", async () => {
    await repo.createTemplate({
      call_name: "with-model",
      title: "With model",
      target_provider: "codex",
      model: "gpt-5.5",
      prompt_template: "do ${x}",
      input_schema: [{ name: "x", type: "string", required: true }],
    });
    const r = await svc.invoke({ call_name: "with-model", args: { x: "y" } });
    expect(r.ok).toBe(true);
    const req = spawnCalls[0] as { args?: string[]; provider: string };
    expect(req.provider).toBe("codex");
    expect(req.args).toEqual(["--model", "gpt-5.5", "-c", 'model_reasoning_effort="low"']);
  });

  it("passes one-shot Codex runtime options to spawn args", async () => {
    const r = await svc.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      options: { model_reasoning_effort: "high" },
    });
    expect(r.ok).toBe(true);
    const req = spawnCalls[0] as { args?: string[]; provider: string };
    expect(req.provider).toBe("codex");
    expect(req.args).toEqual(["-c", 'model_reasoning_effort="high"']);
    if (!r.ok) return;
    expect(r.run.effort_level).toBe("high");
    expect(r.run.effort_source).toBe("one-shot");
  });

  it("keeps a one-shot codex override on the native codex lane", async () => {
    const r = await svc.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      overrides: { provider: "codex", model: "gpt-5.6-sol", reasoning_effort: "xhigh" },
    });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    const req = spawnCalls[0] as { provider: string; args?: string[] };
    expect(req.provider).toBe("codex");
    expect(req.args).toEqual([
      "--model",
      "gpt-5.6-sol",
      "-c",
      'model_reasoning_effort="xhigh"',
    ]);
    expect(r.run.target_provider).toBe("codex");
  });

  it("rejects an invalid explicit effort instead of silently defaulting", async () => {
    const r = await svc.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      options: { model_reasoning_effort: "impossible" },
    });
    expect(r).toMatchObject({ ok: false, error: "invalid codex effort: impossible" });
    expect(spawnCalls).toEqual([]);
  });

  it("uses template default runtime options and lets invoke override them", async () => {
    await repo.createTemplate({
      call_name: "with-default-options",
      title: "With default options",
      target_provider: "codex",
      runtime_options: { model_reasoning_effort: "medium" },
      prompt_template: "do ${x}",
      input_schema: [{ name: "x", type: "string", required: true }],
    });

    const r1 = await svc.invoke({ call_name: "with-default-options", args: { x: "y" } });
    expect(r1.ok).toBe(true);
    expect((spawnCalls[0] as { args?: string[] }).args).toEqual([
      "-c",
      'model_reasoning_effort="medium"',
    ]);

    const r2 = await svc.invoke({
      call_name: "with-default-options",
      args: { x: "z" },
      options: { model_reasoning_effort: "high" },
    });
    expect(r2.ok).toBe(true);
    expect((spawnCalls[1] as { args?: string[] }).args).toEqual([
      "-c",
      'model_reasoning_effort="high"',
    ]);
  });

  it("supports one-shot provider/model/reasoning overrides without changing the template", async () => {
    const r = await svc.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      options: { fast_mode: true },
      overrides: { provider: "claude", model: "claude-sonnet-5", reasoning_effort: "high" },
    });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    const req = spawnCalls[0] as { provider: string; args?: string[]; env?: Record<string, string> };
    expect(req.provider).toBe("claude");
    expect(req.args).toEqual(["--model", "claude-sonnet-5", "--effort", "high"]);
    expect(r.run.target_provider).toBe("claude");
    expect(r.run.effort_level).toBe("high");
    expect(r.run.effort_source).toBe("override");
    expect(r.run.effective_model).toBe("claude-sonnet-5");
    expect(r.run.fast_mode).toBe(1);
    expect(req.env?.CONCORDIA_DELEGATION_FAST_MODE).toBe("1");
    expect((await repo.findTemplateByCallName("echo"))?.target_provider).toBe("codex");
  });

  it("starts an Opus delegation with medium effort and extended thinking disabled by default", async () => {
    const r = await svc.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      overrides: { provider: "claude", model: "claude-opus-5" },
    });
    expect(r.ok).toBe(true);
    const req = spawnCalls[0] as { args?: string[]; env?: Record<string, string> };
    expect(req.args).toEqual(["--model", "claude-opus-5", "--effort", "medium"]);
    expect(req.env?.CLAUDE_CODE_DISABLE_THINKING).toBe("1");
    if (!r.ok) return;
    expect(r.run.effort_level).toBe("medium");
    expect(r.run.effort_source).toBe("opus-default");
  });

  it("records parent_session_id and passes run/parent ids to spawned env", async () => {
    const r = await svc.invoke({
      call_name: "echo",
      args: { msg: "hi" },
      parent_session_id: "parent-1",
    });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    const req = spawnCalls[0] as { env?: Record<string, string> };
    expect(r.run.parent_session_id).toBe("parent-1");
    expect(req.env?.CONCORDIA_DELEGATION_RUN_ID).toBe(r.run.id);
    expect(req.env?.CONCORDIA_DELEGATION_PARENT_SESSION_ID).toBe("parent-1");
    expect(req.env?.CONCORDIA_PARENT_SESSION_ID).toBe("parent-1");
  });

  it("automatically selects and records Codex effort when unspecified", async () => {
    const r = await svc.invoke({ call_name: "echo", args: { msg: "hi" } });
    expect(r.ok).toBe(true);
    const req = spawnCalls[0] as { args?: string[] };
    expect(req.args).toEqual(["-c", 'model_reasoning_effort="low"']);
    if (!r.ok) return;
    expect(r.run.effort_level).toBe("low");
    expect(r.run.effort_source).toBe("auto-baseline");
    expect(r.run.effort_bucket).toBe("routine");
  });

  it("uses the growth blackbox when configured", async () => {
    const blackboxService = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      effortBlackbox: new DelegationEffortBlackbox(db, async () => ({
        ok: true,
        stdout: '{"effort":"high","confidence":0.9,"rationale":"uncertain task"}',
        stderr: "",
      })),
      spawn: (req) => {
        spawnCalls.push(req);
        return { ok: true, pid: 3, command: ["stub", req.provider] };
      },
    });
    const r = await blackboxService.invoke({ call_name: "echo", args: { msg: "hi" } });
    if (!r.ok) throw new Error("expected ok");
    expect((spawnCalls[0] as { args?: string[] }).args).toEqual(["-c", 'model_reasoning_effort="high"']);
    expect(r.run.effort_source).toBe("blackbox-llm");
    expect(r.run.effort_decision_id).toEqual(expect.any(Number));
    blackboxService.recordEffortOutcome(r.run, "completed");
  });

  it("injects Concordia context block into the prompt file", async () => {
    const r = await svc.invoke({ call_name: "echo", args: { msg: "hi" } });
    if (!r.ok) throw new Error("expected ok");
    const file = readFileSync(r.prompt_file_path, "utf8");
    expect(file).toContain("Concordia コンテキスト");
    // 起動後の報告ファースト指示が含まれる
    expect(file).toContain("これから何をするか");
    // 「勝手に作業しない」 ガードが含まれる
    expect(file).toContain("勝手に作業しない");
    // persona 機構は撤去済み: 人格ブロック / persona 行は出ない
    expect(file).not.toContain("割り当て人格");
    expect(file).not.toContain("- persona:");
  });

  it("records spawn_failed when spawner returns error", async () => {
    const failing = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => ({ ok: false, error: "wt.exe not found" }),
    });
    const r = await failing.invoke({ call_name: "echo", args: { msg: "x" } });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(r.run.status).toBe("spawn_failed");
    expect(r.run.error).toContain("wt.exe");
  });

  it("default_cwd: expands ${var} from args when caller does not provide cwd", async () => {
    // cwd は spawn 前に実在を検証されるため、 実体のあるディレクトリを使う
    // (以前は "/repos/myrepo" という架空パスで、 検証が無いことに依存していた)。
    // branch を渡さないので git checkout であることまでは要求されない。
    const parent = mkdtempSync(join(tmpdir(), "deleg-cwd-"));
    const repoRoot = join(parent, "myrepo");
    mkdirSync(repoRoot, { recursive: true });
    await repo.createTemplate({
      call_name: "cwd-template",
      title: "CWD Template",
      target_provider: "codex",
      prompt_template: "do ${task}",
      input_schema: [
        { name: "task", type: "string", required: true },
        { name: "repo", type: "string", required: false },
      ],
      default_cwd: join(parent, "${repo}"),
    });
    try {
      const r = await svc.invoke({
        call_name: "cwd-template",
        args: { task: "build", repo: "myrepo" },
      });
      expect(r.ok).toBe(true);
      const req = spawnCalls[0] as { cwd?: string };
      expect(req.cwd).toBe(repoRoot);
    } finally {
      rmSync(parent, { recursive: true, force: true });
    }
  });

  it("default_cwd: refuses to spawn when the resolved cwd does not exist", async () => {
    // 2026-09-05 の事故。 実在しない .wt-* を cwd に渡すと wt.exe の -d が効かず、
    // cwd が親を辿って共有 checkout へ着地していた。 spawn 前に止める。
    const missing = join(tmpdir(), "deleg-cwd-missing", "does-not-exist");
    await repo.createTemplate({
      call_name: "cwd-missing",
      title: "CWD Missing",
      target_provider: "claude",
      prompt_template: "do ${task}",
      input_schema: [{ name: "task", type: "string", required: true }],
      default_cwd: missing,
    });
    const r = await svc.invoke({ call_name: "cwd-missing", args: { task: "build" } });
    expect(r.ok).toBe(false);
    expect(r.ok === false && r.error).toContain("does not exist");
    expect(spawnCalls).toHaveLength(0);
  });

  it("branch + worktree rewrites the spawned cwd without switching the source repo", async () => {
    const repoRoot = mkdtempSync(join(tmpdir(), "deleg-wt-repo-"));
    const worktreeRoot = join(dirname(repoRoot), `${repoRoot.split(/[\\/]/).pop()}-feat-delegation-wt`);
    rmSync(worktreeRoot, { recursive: true, force: true });
    initGitRepo(repoRoot);
    const sourceBranch = git(repoRoot, ["rev-parse", "--abbrev-ref", "HEAD"]).trim();
    await repo.createTemplate({
      call_name: "branch-wt",
      title: "Branch WT",
      target_provider: "claude",
      prompt_template: "do ${task}",
      input_schema: [{ name: "task", type: "string", required: true }],
      default_cwd: repoRoot,
    });

    try {
      const r = await svc.invoke({
        call_name: "branch-wt",
        args: { task: "build" },
        branch: "feat/delegation-wt",
      });

      expect(r.ok).toBe(true);
      if (!r.ok) return;
      const req = spawnCalls[0] as { cwd?: string; provider: string };
      expect(req.provider).toBe("claude");
      expect(req.cwd).toBe(worktreeRoot);
      expect(r.spawn_cwd).toBe(worktreeRoot);
      expect(r.spawn_branch).toBe("feat/delegation-wt");
      expect(r.spawn_worktree_created).toBe(true);
      expect(r.run.spawn_cwd).toBe(worktreeRoot);
      expect(r.run.spawn_branch).toBe("feat/delegation-wt");
      expect(r.run.spawn_worktree_path).toBe(worktreeRoot);
      expect(r.run.spawn_worktree_created).toBe(1);
      expect(existsSync(join(worktreeRoot, ".git"))).toBe(true);
      expect(git(repoRoot, ["rev-parse", "--abbrev-ref", "HEAD"]).trim()).toBe(sourceBranch);
      expect(git(worktreeRoot, ["rev-parse", "--abbrev-ref", "HEAD"]).trim()).toBe("feat/delegation-wt");
    } finally {
      if (existsSync(join(worktreeRoot, ".git"))) {
        git(repoRoot, ["worktree", "remove", "--force", worktreeRoot]);
      }
      rmSync(worktreeRoot, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
      rmSync(repoRoot, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
    }
  }, REAL_GIT_WORKTREE_TIMEOUT_MS);

  // Astra With Sidecar: 子は親の作業 commit (base_ref) から始める (spec/feature/astra-with-sidecar.md)。
  it("starts a new worktree from base_ref instead of local main", async () => {
    const repoRoot = mkdtempSync(join(tmpdir(), "deleg-base-repo-"));
    const worktreeRoot = join(dirname(repoRoot), `${repoRoot.split(/[\\/]/).pop()}-sidecar-base`);
    rmSync(worktreeRoot, { recursive: true, force: true });
    initGitRepo(repoRoot);
    const baseCommit = git(repoRoot, ["rev-parse", "HEAD"]).trim();
    writeFileSync(join(repoRoot, "later.txt"), "later\n");
    git(repoRoot, ["add", "later.txt"]);
    git(repoRoot, ["commit", "-m", "later"]);
    await repo.createTemplate({
      call_name: "base-ref-wt",
      title: "Base Ref WT",
      target_provider: "claude",
      prompt_template: "do ${task}",
      input_schema: [{ name: "task", type: "string", required: true }],
      default_cwd: repoRoot,
    });

    try {
      const r = await svc.invoke({
        call_name: "base-ref-wt",
        args: { task: "build" },
        branch: "sidecar/base",
        worktree: true,
        base_ref: baseCommit,
      });
      expect(r.ok).toBe(true);
      if (!r.ok) return;
      expect(r.spawn_worktree_path).toBe(worktreeRoot);
      expect(git(worktreeRoot, ["rev-parse", "HEAD"]).trim()).toBe(baseCommit);
      expect(existsSync(join(worktreeRoot, "later.txt"))).toBe(false);
    } finally {
      if (existsSync(join(worktreeRoot, ".git"))) {
        git(repoRoot, ["worktree", "remove", "--force", worktreeRoot]);
      }
      rmSync(worktreeRoot, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
      rmSync(repoRoot, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
    }
  }, REAL_GIT_WORKTREE_TIMEOUT_MS);

  // 交代の後継は既存の Actio task を続けるので、新しい task を封印しない。
  it("does not seal a new Actio task when the caller owns the task binding", async () => {
    const created: unknown[] = [];
    const reads: string[] = [];
    const taskStore = {
      create: async (input: unknown) => { created.push(input); throw new Error("must not create"); },
      read: async (_repo: string, reference: string) => { reads.push(reference); return {}; },
    };
    const sealed = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => ({ ok: true, pid: 1, command: ["stub"] }),
      taskStore: () => taskStore as never,
      concordiaUrl: "http://127.0.0.1:11111",
    });
    const cwd = mkdtempSync(join(tmpdir(), "deleg-binding-"));
    await repo.createTemplate({
      call_name: "binding-impl",
      title: "実装委託 (binding)",
      target_provider: "claude",
      prompt_template: "continue ${task}",
      input_schema: [
        { name: "task", type: "string", required: true },
        { name: "taskflow_reference", type: "string", required: false },
      ],
      default_cwd: cwd,
    });
    try {
      const r = await sealed.invoke({
        call_name: "binding-impl",
        args: { task: "handoff brief", taskflow_reference: "actio:task-a" },
        task_binding: "caller",
      });
      expect(r.ok).toBe(true);
      expect(created).toEqual([]);
      expect(reads).toEqual(["actio:task-a"]);
      if (r.ok) expect(JSON.parse(r.run.args_json)).toMatchObject({ taskflow_reference: "actio:task-a" });
    } finally {
      rmSync(cwd, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
    }
  });

  // デイリーゴールの Actio task は任意 (spec/feature/daily-goal-run.md)。 呼び出し元が追跡を持ち
  // task を指定しないときは、 task を作らず参照も要求せずに起動する。
  it("launches a caller-bound implementation run without an Actio task reference", async () => {
    const created: unknown[] = [];
    const reads: string[] = [];
    const taskStore = {
      create: async (input: unknown) => { created.push(input); throw new Error("must not create"); },
      read: async (_repo: string, reference: string) => { reads.push(reference); return {}; },
    };
    let spawned = 0;
    const sealed = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => { spawned += 1; return { ok: true, pid: 1, command: ["stub"] }; },
      taskStore: () => taskStore as never,
      concordiaUrl: "http://127.0.0.1:11111",
    });
    const cwd = mkdtempSync(join(tmpdir(), "deleg-binding-none-"));
    await repo.createTemplate({
      call_name: "binding-none-impl",
      title: "実装委託 (binding none)",
      target_provider: "claude",
      prompt_template: "goal ${task}",
      input_schema: [{ name: "task", type: "string", required: true }],
      default_cwd: cwd,
    });
    try {
      const r = await sealed.invoke({
        call_name: "binding-none-impl",
        args: { task: "daily goal brief" },
        task_binding: "caller",
      });
      expect(r.ok).toBe(true);
      expect(created).toEqual([]);
      expect(reads).toEqual([]);
      expect(spawned).toBe(1);
      if (r.ok) expect(JSON.parse(r.run.args_json).taskflow_reference).toBeUndefined();
    } finally {
      rmSync(cwd, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
    }
  });

  // CC-AT-TEAM-02 C-1 / C-4: a seal failure is classified, and no run is created.
  it("returns the classified seal failure with candidate teams and creates no run", async () => {
    const created: Array<{ teamId?: string | null }> = [];
    const taskStore = {
      create: async (input: { teamId?: string | null }) => {
        created.push(input);
        throw new ActioTeamSelectionError(["team_a", "team_b"]);
      },
    };
    let spawned = 0;
    const sealed = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => { spawned += 1; return { ok: true, pid: 1, command: ["stub"] }; },
      taskStore: () => taskStore as never,
      concordiaUrl: "http://127.0.0.1:11111",
    });
    const cwd = mkdtempSync(join(tmpdir(), "deleg-team-"));
    await repo.createTemplate({
      call_name: "team-impl",
      title: "実装委託 (team)",
      target_provider: "claude",
      prompt_template: "implement ${task}",
      input_schema: [{ name: "task", type: "string", required: true }],
      default_cwd: cwd,
    });
    try {
      const r = await sealed.invoke({
        call_name: "team-impl", args: { task: "x" }, actio_team_id: "team_unknown", parent_session_id: "parent-team",
      });
      expect(r.ok).toBe(false);
      if (r.ok) return;
      expect(r.error).toBe(SEAL_FAILURE_ERROR);
      expect(r.details).toMatchObject({ code: "actio_team_invalid", candidate_team_ids: ["team_a", "team_b"] });
      expect(JSON.stringify(r.details)).not.toContain("Actio team is not registered");
      expect(created[0]?.teamId).toBe("team_unknown");
      expect(spawned).toBe(0);
      expect(await repo.listRunsByParentSession("parent-team")).toEqual([]);
    } finally {
      rmSync(cwd, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
    }
  });
});

// パートタイマーは実装委託と別書式で渡す。 以前は 19 本全員が実装マニュアル +
// buildImplementationInject を被り、 195 行の prompt のうちタスク本文が 29 行 (15%) しか
// 無く、 しかも「PR を出せ」「サービスを起動するな」が本文と矛盾していた。
describe("DelegationService.invoke — parttimer", () => {
  let repo: DelegationRepo;
  let promptsDir: string;
  let svc: DelegationService;
  let memoriaCalls: number;

  beforeEach(async () => {
    repo = new DelegationRepo(testDbPort(makeTestDb()));
    promptsDir = mkdtempSync(join(tmpdir(), "deleg-pt-"));
    memoriaCalls = 0;
    svc = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      concordiaUrl: "http://127.0.0.1:11111",
      spawn: () => ({ ok: true, pid: 1, command: ["stub"] }),
      injectManual: async (kind) => (kind === "雑用" ? "読み取りだけなら git 操作は不要。" : "worktree を生成 → PR"),
      mentionUserId: () => "999888777",
      commandPatterns: async () => "## 定型手順" + String.fromCharCode(10) + "- pattern block",
      memoria: () => {
        memoriaCalls += 1;
        return {
          createTask: async () => ({ id: 1 }),
          taskApiUrl: (id: string | number) => `http://127.0.0.1:5180/api/tasks/${id}`,
        };
      },
    });
    await repo.createTemplate({
      call_name: "quaestor-mail-sweep",
      title: "メール監視",
      target_provider: "claude",
      category: "parttimer",
      prompt_template: "## Quaestor メール監視" + String.fromCharCode(10) + "- POST /v1/mail/sweep を 1 回だけ呼ぶ。",
    });
  });

  afterEach(() => {
    rmSync(promptsDir, { recursive: true, force: true });
  });

  it("タスク本文を prompt file の先頭に置く", async () => {
    const r = await svc.invoke({ call_name: "quaestor-mail-sweep", args: {}, cwd: tmpdir() });
    if (!r.ok) throw new Error("expected ok");
    const file = readFileSync(r.prompt_file_path, "utf8");

    expect(file.split(String.fromCharCode(10))[0]).toBe("# メール監視");
    expect(file).toContain("POST /v1/mail/sweep を 1 回だけ呼ぶ。");
    expect(file.indexOf("mail/sweep")).toBeLessThan(200);
  });

  it("実装委託の前置き・完了条件・コミット代行を載せない", async () => {
    const r = await svc.invoke({ call_name: "quaestor-mail-sweep", args: {}, cwd: tmpdir() });
    if (!r.ok) throw new Error("expected ok");
    const file = readFileSync(r.prompt_file_path, "utf8");

    for (const forbidden of [
      "## Concordia コンテキスト",
      "## 実装タスク",
      "### なぜ (why)",
      "着手時バンドル",
      "Revisor local PR を提出した",
      "## コミット (自分で git commit しなくてよい)",
      "## Args",
      "## Runtime Options",
      "worktree を生成 → PR",
      "## 定型手順",
      "サービスの起動・再起動・起動テストはしない",
    ]) {
      expect(file, forbidden).not.toContain(forbidden);
    }
  });

  it("雑用マニュアルと解決済みメンションを載せ、終わり方を 1 系統で示す", async () => {
    const r = await svc.invoke({ call_name: "quaestor-mail-sweep", args: {} });
    if (!r.ok) throw new Error("expected ok");
    const file = readFileSync(r.prompt_file_path, "utf8");

    expect(file).toContain("読み取りだけなら git 操作は不要。");
    expect(file).toContain("`<@999888777> `");
    expect(file).toContain("/v1/delegation/runs/" + r.run.id + "/status");
    expect(file).toContain("/v1/shutdown");
    expect(file.match(/## 終わり方/g)).toHaveLength(1);
  });

  it("Memoria の追跡タスクを起票しない (定時作業は毎回起票すると溜まるだけ)", async () => {
    const r = await svc.invoke({ call_name: "quaestor-mail-sweep", args: {} });
    if (!r.ok) throw new Error("expected ok");
    expect(memoriaCalls).toBe(0);
    expect(r.run.memoria_task_id).toBeNull();
    expect(r.run.category).toBe("parttimer");
  });
});

describe("DelegationService.invokeDefinition", () => {
  let db: ReturnType<typeof makeTestDb>;
  let repo: DelegationRepo;
  let promptsDir: string;
  let svc: DelegationService;
  const spawnCalls: Array<unknown> = [];

  beforeEach(() => {
    db = makeTestDb();
    repo = new DelegationRepo(testDbPort(db));
    promptsDir = mkdtempSync(join(tmpdir(), "deleg-defn-test-"));
    spawnCalls.length = 0;
    svc = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: (req) => {
        spawnCalls.push(req);
        return { ok: true, pid: 777, command: ["wt.exe", req.provider] };
      },
    });
  });

  afterEach(() => {
    rmSync(promptsDir, { recursive: true, force: true });
  });

  it("invokes a DelegationDefinition directly without global template lookup", async () => {
    const def: DelegationDefinition = {
      template_id: null, // subsidiary-owned, not a global template
      call_name: "custom-task",
      title: "Custom Task",
      target_provider: "codex",
      model: null,
      prompt_template: "Custom: ${task}",
      input_schema: JSON.stringify([{ name: "task", type: "string", required: true }]),
      default_cwd: null,
      project: null,
      emoji: "",
    };
    const r = await svc.invokeDefinition(def, {
      args: { task: "do it" },
      spawn: false,
      subsidiary_id: " subsidiary-1 ",
    });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(r.rendered_prompt).toBe("Custom: do it");
    // subsidiary-owned copy → template_id is null
    expect(r.run.template_id).toBeNull();
    expect(r.run.category).toBeNull();
    expect(r.run.call_name).toBe("custom-task");
    expect(r.run.subsidiary_id).toBe("subsidiary-1");
    expect(spawnCalls.length).toBe(0);
  });

  it("invokeDefinition bypasses is_active check — inactive global template does not block", async () => {
    // Create an inactive global template
    await repo.createTemplate({
      call_name: "shared-name",
      title: "Global (inactive)",
      target_provider: "codex",
      prompt_template: "global ${x}",
      input_schema: [{ name: "x", type: "string", required: true }],
      is_active: false,
    });
    // invokeDefinition uses a provided subsidiary copy directly — no lookup, no is_active check
    const def: DelegationDefinition = {
      template_id: null,
      call_name: "shared-name",
      title: "Subsidiary copy",
      target_provider: "codex",
      model: null,
      prompt_template: "subsidiary ${x}",
      input_schema: JSON.stringify([{ name: "x", type: "string", required: true }]),
      default_cwd: null,
      project: null,
      emoji: "",
    };
    const r = await svc.invokeDefinition(def, { args: { x: "hello" }, spawn: false });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    // Uses the subsidiary copy's prompt, not the inactive global template
    expect(r.rendered_prompt).toBe("subsidiary hello");
  });

  it("invokeDefinition with template_id records that id on the run row", async () => {
    const globalTpl = await repo.createTemplate({
      call_name: "global-tpl",
      title: "Global",
      target_provider: "codex",
      prompt_template: "global ${x}",
      input_schema: [{ name: "x", type: "string", required: true }],
    });
    const def: DelegationDefinition = {
      template_id: globalTpl.id, // referencing the global template id
      call_name: "global-tpl",
      title: "Global",
      target_provider: "codex",
      model: null,
      prompt_template: "global ${x}",
      input_schema: JSON.stringify([{ name: "x", type: "string", required: true }]),
      default_cwd: null,
      project: null,
      emoji: "",
    };
    const r = await svc.invokeDefinition(def, { args: { x: "val" }, spawn: false });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(r.run.template_id).toBe(globalTpl.id);
  });
});

function initGitRepo(repoRoot: string): void {
  git(repoRoot, ["init", "-b", "main"]);
  // The fixture and the linked worktrees share this local hook setting.
  git(repoRoot, ["config", "--local", "core.hooksPath", join(repoRoot, ".git", "fixture-hooks")]);
  git(repoRoot, ["config", "user.email", "concordia-test@example.invalid"]);
  git(repoRoot, ["config", "user.name", "Concordia Test"]);
  writeFileSync(join(repoRoot, "README.md"), "test\n", "utf8");
  git(repoRoot, ["add", "README.md"]);
  git(repoRoot, ["commit", "-m", "init"]);
}

function git(cwd: string, args: string[]): string {
  return execFileSync(process.platform === "win32" ? "git.exe" : "git", args, {
    cwd,
    encoding: "utf8",
    stdio: ["ignore", "pipe", "pipe"],
  });
}
