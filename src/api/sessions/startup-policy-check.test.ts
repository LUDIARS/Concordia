// @spec 初期ポリシーの版と照合
import { expect, it, vi } from "vitest";
import { createRepositorySearchGuidance } from "../../control/repo-search-capabilities.js";
import { Hono } from "hono";
import { makeTestDb, testDbPort } from "../../../tests/helpers/db.js";
import { SessionsRepo } from "../../db/sessions-repo.js";
import { ProjectCodesRepo } from "../../db/project-codes-repo.js";
import { deliverScheduledStartupPolicy, refreshStartupPolicy, registerStartupPolicyCheck, resolveStartupPolicy } from "./startup-policy-check.js";
import { STARTUP_POLICY_KEY, readStartupPolicy } from "../../control/startup-policy.js";
import type { ProjectStartupWorkflow } from "../../control/project-startup-workflow.js";
import { mkdtemp, mkdir, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { EXPLICIT_CONTEXT_BINDING_KEY, HUMAN_CONVERSATION_KEY } from "../../control/inject-context-presence.js";

async function fixture() {
  const db = makeTestDb();
  const repo = new SessionsRepo(testDbPort(db));
  const projectCodes = new ProjectCodesRepo(testDbPort(db));
  await repo.insertSession({ id: "policy-fixture", provider: "codex-cli", repo_path: "E:/fixture/project",
    repo_origin: "https://example.invalid/policy.git", branch: "feat/policy", host: "fixture",
    started_at: 1, last_seen_at: 1, transcript_path: null, metadata: null });
  const state = { workflow: "github" as ProjectStartupWorkflow };
  const deps = { repo, projectCodes, resolveWorkspaceRoots: () => [], resolveProjectStartupWorkflow: async () => state.workflow };
  const app = new Hono();
  registerStartupPolicyCheck(app, deps);
  return { db, repo, deps, state, app };
}

it("uses the initial resolver snapshot without injecting it twice", async () => {
  const { repo, deps } = await fixture();
  const { policy } = await resolveStartupPolicy(deps, (await repo.findSession("policy-fixture"))!);
  expect(policy.text).not.toContain("Workflow");
  await repo.mergeMetadata("policy-fixture", { [STARTUP_POLICY_KEY]: policy });
  expect(await refreshStartupPolicy(deps, "policy-fixture")).toMatchObject({ changed: false, delivery: "unconfirmed" });
  expect(await repo.recentEvents("policy-fixture", 10)).toHaveLength(0);
});

it("replaces a scheduled initial policy and delivers the full text only once", async () => {
  const { repo, deps } = await fixture();
  const { policy: initial } = await resolveStartupPolicy(deps, (await repo.findSession("policy-fixture"))!, null, false);
  await repo.mergeMetadata("policy-fixture", { [STARTUP_POLICY_KEY]: { ...initial, delivery: "scheduled" } });
  // 登録直後に branch が確定して再計算されても、予約中の案内を差し替えるだけで送らない。
  await repo.patchSession("policy-fixture", { branch: "main" });
  await refreshStartupPolicy(deps, "policy-fixture");
  await refreshStartupPolicy(deps, "policy-fixture");
  expect(await repo.recentEvents("policy-fixture", 10)).toHaveLength(0);
  const scheduled = readStartupPolicy((await repo.findSession("policy-fixture"))!.metadata)!;
  expect(scheduled).toMatchObject({ delivery: "scheduled" });
  expect(scheduled.fields.branch).toBe("main");

  const delivered = await deliverScheduledStartupPolicy(deps, "policy-fixture", initial.revision);
  expect(delivered).toBe(scheduled.text);
  expect(await deliverScheduledStartupPolicy(deps, "policy-fixture", initial.revision)).toBeNull();
  const injects = (await repo.recentEvents("policy-fixture", 10)).filter((event) => event.kind === "inject");
  expect(injects).toHaveLength(1);
  expect(readStartupPolicy((await repo.findSession("policy-fixture"))!.metadata)).toMatchObject({ delivery: "queued" });
  // 配送後に変わらなければ差分も出ない。
  expect((await refreshStartupPolicy(deps, "policy-fixture")).changed).toBe(false);
});

it("repairs missing policy without tracking workflow changes", async () => {
  const { repo, deps, state } = await fixture();
  expect((await refreshStartupPolicy(deps, "policy-fixture")).changed).toBe(true);
  state.workflow = "revisor";
  expect((await refreshStartupPolicy(deps, "policy-fixture")).changed).toBe(false);
  const events = repo.recentEvents("policy-fixture", 10);
  expect(await events).toHaveLength(1);
  expect((await refreshStartupPolicy(deps, "policy-fixture")).changed).toBe(false);
});

it("sends no policy update to a session of a department that takes the initial inject only (departments.md §9.5)", async () => {
  const { repo, deps } = await fixture();
  await repo.insertSession({ id: "consult-fixture", provider: "claude-code", repo_path: "E:/fixture/consult",
    repo_origin: null, branch: null, host: "fixture", started_at: 1, last_seen_at: 1, transcript_path: null,
    metadata: null, department_id: "dept-qa" });
  const consultDeps = { ...deps, departmentStartupInject: (id: string) => (id === "dept-qa" ? "initial-only" as const : "full" as const) };
  // 方針が未保存でも (通常は修復の注入が出る) 、 初期だけの部署には何も送らない。
  expect((await refreshStartupPolicy(consultDeps, "consult-fixture")).changed).toBe(false);
  expect(await repo.recentEvents("consult-fixture", 10)).toHaveLength(0);
});

it("reports a hook binding mismatch without replacing the registered worktree", async () => {
  const { repo, app } = await fixture();
  const response = await app.request("/policy-fixture/startup-policy-check", { method: "POST",
    headers: { "content-type": "application/json" }, body: JSON.stringify({ cwd: "E:/fixture", branch: "main", provider: "claude-code" }) });
  expect(await response.json()).toMatchObject({ ok: false, reason: "binding_mismatch" });
  expect((await repo.findSession("policy-fixture"))?.repo_path).toBe("E:/fixture/project");
  expect(await repo.recentEvents("policy-fixture", 10)).toHaveLength(0);
});

it("does not query workflow when its registry is unavailable", async () => {
  const { deps, repo } = await fixture();
  await refreshStartupPolicy(deps, "policy-fixture");
  let called = false;
  deps.resolveProjectStartupWorkflow = async () => { called = true; throw new Error("unavailable"); };
  await refreshStartupPolicy(deps, "policy-fixture");
  const snapshot = readStartupPolicy((await repo.findSession("policy-fixture"))!.metadata)!;
  expect(snapshot.fields).not.toHaveProperty("workflow");
  expect(snapshot.text).not.toContain("Workflow");
  expect(called).toBe(false);
});

it("does not publish a stale resolution after the branch changes", async () => {
  const { deps, repo } = await fixture();
  const pending = refreshStartupPolicy(deps, "policy-fixture");
  await repo.patchSession("policy-fixture", { branch: "feat/new" });
  expect(await pending).toMatchObject({ stale: true, changed: false });
  expect(await repo.recentEvents("policy-fixture", 10)).toHaveLength(0);
});

it("deduplicates simultaneous checks", async () => {
  const { deps, repo } = await fixture();
  await Promise.all([refreshStartupPolicy(deps, "policy-fixture"), refreshStartupPolicy(deps, "policy-fixture")]);
  expect(await repo.recentEvents("policy-fixture", 10)).toHaveLength(1);
});

it("selects the last registered work project over the startup repository", async () => {
  const { deps, repo } = await fixture();
  await deps.projectCodes.register({ code: "GLab", project: "GLAB", repoPath: "E:/fixture/GLAB",
    repoOrigin: "https://example.invalid/glab.git", addedBy: "fixture" });
  await deps.projectCodes.update("GLab", { dddEnabled: true, testsRequired: true });
  const lookups: unknown[] = [];
  const policyDeps = { ...deps, resolveProjectStartupWorkflow: async (path: string, origin: string | null) => {
    lookups.push([path, origin]);
    return "revisor" as const;
  } };
  for (const target of ["GLab", "E:\\fixture\\GLAB", "GLAB"]) {
    await repo.patchSession("policy-fixture", { target_project: target });
    const { policy } = await resolveStartupPolicy(policyDeps, (await repo.findSession("policy-fixture"))!);
    expect(policy.fields).toMatchObject({ projectCode: "GLab",
      projectRoot: "E:/fixture/GLAB", repo: "E:/fixture/project", branch: "feat/policy" });
    expect(policy.fields.requirements).toContain("DDD=true; tests=true");
  }
  expect(lookups).toEqual([]);
});

it("follows repo_path over a stale target_project and reports the changed project in the delta", async () => {
  const { deps, repo } = await fixture();
  await deps.projectCodes.register({ code: "An", project: "Anatomia", repoPath: "E:/fixture/Anatomia",
    repoOrigin: null, addedBy: "fixture" });
  await deps.projectCodes.register({ code: "Cc", project: "Concordia", repoPath: "E:/fixture/Concordia",
    repoOrigin: null, addedBy: "fixture" });
  await deps.projectCodes.update("An", { testsRequired: true });
  await deps.projectCodes.update("Cc", { testsRequired: true, contractEnabled: true });
  await repo.patchSession("policy-fixture", { target_project: "An", repo_path: "E:/fixture/Anatomia/.wt-task" });
  await refreshStartupPolicy(deps, "policy-fixture");
  const before = readStartupPolicy((await repo.findSession("policy-fixture"))!.metadata)!;
  expect(before.fields).toMatchObject({ projectCode: "An", projectRoot: "E:/fixture/Anatomia" });

  await repo.patchSession("policy-fixture", { repo_path: "E:/fixture/Concordia" });
  expect((await refreshStartupPolicy(deps, "policy-fixture")).changed).toBe(true);
  const after = readStartupPolicy((await repo.findSession("policy-fixture"))!.metadata)!;
  expect(after.fields).toMatchObject({ repo: "E:/fixture/Concordia", projectCode: "Cc", projectRoot: "E:/fixture/Concordia" });
  expect(after.fields.requirements).toContain("workContract=true");
  expect(after.fields.process).toContain("E:/fixture/Concordia");
  expect(after.fields.process).not.toContain("E:/fixture/Anatomia");
  const update = (await repo.recentEvents("policy-fixture", 10)).map((event) => JSON.stringify(event.payload))
    .find((payload) => payload.includes("[Cc policy update]")) ?? "";
  expect(update).toContain("projectRoot: E:/fixture/Concordia");
  expect(update).toContain("projectCode: Cc");
  expect(update).toContain("process: ");
});

it("does not fall back to the startup workflow for an unresolved explicit target", async () => {
  const { deps, repo } = await fixture();
  await repo.patchSession("policy-fixture", { target_project: "missing-code" });
  let called = false;
  deps.resolveProjectStartupWorkflow = async () => { called = true; return "github"; };
  const { policy } = await resolveStartupPolicy(deps, (await repo.findSession("policy-fixture"))!);
  expect(policy.fields).toMatchObject({ projectCode: "unknown", requirements: "unknown" });
  expect(called).toBe(false);
});

it("does not reuse the startup origin for a local-only work project", async () => {
  const { deps, repo } = await fixture();
  await deps.projectCodes.register({ code: "Local", project: "Local", repoPath: "E:/fixture/local", repoOrigin: null, addedBy: "fixture" });
  await repo.patchSession("policy-fixture", { target_project: "Local" });
  let observed: unknown;
  const result = await resolveStartupPolicy({ ...deps, resolveProjectStartupWorkflow: async (path, origin) => {
    observed = [path, origin]; return "unknown";
  } }, (await repo.findSession("policy-fixture"))!);
  expect(observed).toBeUndefined();
  expect(result.policy.fields.searchCapabilities).toBe("");
  expect(result.policy.fields.projectCode).toBe("Local");
});

it("adds bounded search guidance only after selecting a registered repository", async () => {
  const root = await mkdtemp(join(tmpdir(), "cc-policy-search-"));
  try {
    await mkdir(join(root, "src"));
    await writeFile(join(root, "tsconfig.json"), "{}", "utf8");
    await writeFile(join(root, "src", "feature.ts"), "export const feature = 1", "utf8");
    const { deps, repo } = await fixture();
    const unknown = await resolveStartupPolicy(deps, (await repo.findSession("policy-fixture"))!);
    expect(unknown.policy.fields.searchCapabilities).toBe("");
    await deps.projectCodes.register({ code: "Search", project: "Search", repoPath: root, repoOrigin: null, addedBy: "fixture" });
    await repo.patchSession("policy-fixture", { target_project: "Search", repo_path: root });
    // vitest は isolate: false で動くので、プロセス共通の観測器は別のテストの観測で枠が埋まりうる。
    // このテストは自分専用の観測器を使い、全体実行の負荷に合わせて上限も伸ばす。
    const searchGuidance = createRepositorySearchGuidance({ inspectionTimeoutMs: 15_000 });
    const selected = await resolveStartupPolicy({ ...deps, searchGuidance, searchObservationTimeoutMs: 18_000 }, (await repo.findSession("policy-fixture"))!);
    expect(selected.policy.fields.searchCapabilities).toContain("typescript");
    expect(selected.policy.fields.searchCapabilities).toContain("作業先端末の実行可否は未確認");
  } finally { await rm(root, { recursive: true, force: true }); }
}, 30_000); // 確定したリポジトリでは Cc ホストの検索手段を実際に調べる。全体実行の負荷では既定の 5 秒を超える。

it("discards a resolution when only the work target changed while lookup was pending", async () => {
  const { deps, repo } = await fixture();
  const pending = refreshStartupPolicy(deps, "policy-fixture");
  await repo.patchSession("policy-fixture", { target_project: "new-project" });
  expect(await pending).toMatchObject({ stale: true, changed: false });
  expect(await repo.recentEvents("policy-fixture", 10)).toHaveLength(0);
});

it("adds independent DDD, Pf, and An extensions only after conversation and explicit bind", async () => {
  const { deps, repo } = await fixture();
  await deps.projectCodes.register({ code: "P", project: "project", repoPath: "E:/fixture/project",
    repoOrigin: "https://example.invalid/policy.git", addedBy: "fixture" });
  await deps.projectCodes.update("P", { dddEnabled: true, testsRequired: true });
  const links = vi.fn(async () => ({ praeforma: "http://pf/api/projects/p", anatomia: "" }));
  const scoped = { ...deps, resolveContextLinks: links };
  const initial = (await resolveStartupPolicy(scoped, (await repo.findSession("policy-fixture"))!, null, false)).policy;
  expect(initial.fields.process).not.toContain("DDD 対象の成果報告");
  expect(initial.fields.praeformaContext).toBe("");
  expect(links).not.toHaveBeenCalled();
  await repo.mergeMetadata("policy-fixture", { [HUMAN_CONVERSATION_KEY]: true });
  const cwdOnly = (await resolveStartupPolicy(scoped, (await repo.findSession("policy-fixture"))!, null, false)).policy;
  expect(cwdOnly.fields.praeformaContext).toBe("");
  await repo.mergeMetadata("policy-fixture", { [EXPLICIT_CONTEXT_BINDING_KEY]: {
    repoPath: "E:/fixture/project", repoOrigin: "https://example.invalid/policy.git", branch: "feat/policy", projectCode: "P",
  } });
  const confirmed = (await resolveStartupPolicy(scoped, (await repo.findSession("policy-fixture"))!, null, false)).policy;
  expect(confirmed.fields.process).toContain("DDD 対象の成果報告");
  expect(confirmed.fields.praeformaContext).toContain("http://pf/api/projects/p");
  expect(confirmed.fields.anatomiaContext).toBe("");
  await deps.projectCodes.update("P", { dddEnabled: false });
  const noDdd = (await resolveStartupPolicy(scoped, (await repo.findSession("policy-fixture"))!, null, false)).policy;
  expect(noDdd.fields.process).not.toContain("DDD 対象の成果報告");
  expect(noDdd.fields.praeformaContext).toContain("http://pf/api/projects/p");
});

it("drops a delayed context lookup after the bound target changes", async () => {
  const { deps, repo } = await fixture();
  await deps.projectCodes.register({ code: "P", project: "project", repoPath: "E:/fixture/project",
    repoOrigin: "https://example.invalid/policy.git", addedBy: "fixture" });
  await repo.mergeMetadata("policy-fixture", { [HUMAN_CONVERSATION_KEY]: true,
    [EXPLICIT_CONTEXT_BINDING_KEY]: { repoPath: "E:/fixture/project", repoOrigin: "https://example.invalid/policy.git",
      branch: "feat/policy", projectCode: "P" } });
  let release!: (value: { praeforma: string; anatomia: string }) => void;
  const links = new Promise<{ praeforma: string; anatomia: string }>((resolve) => { release = resolve; });
  const pending = refreshStartupPolicy({ ...deps, resolveContextLinks: () => links }, "policy-fixture");
  await repo.patchSession("policy-fixture", { branch: "feat/other" });
  release({ praeforma: "http://pf/old", anatomia: "http://an/old" });
  expect(await pending).toMatchObject({ stale: true, changed: false });
  expect(await repo.recentEvents("policy-fixture", 10)).toHaveLength(0);
});
