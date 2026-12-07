import { createHash } from "node:crypto";
import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, describe, expect, it, vi } from "vitest";
import { CLOUD_PERSONAL_CONTRACT_REFUSED, CloudWorkRuntime, type CloudRuntimePorts, type CloudWorkInput } from "./runtime-service.js";
import { cloudTargetFixture } from "../../tests/helpers/cloud-target-fixture.js";

const roots: string[] = [];
afterEach(async () => { for (const root of roots.splice(0)) await rm(root, { recursive: true, force: true }); });
const scope = { repositoryKey: "repo-a", subsidiaryId: null };
const input: CloudWorkInput = { attemptId: "attempt-1", targetId: "tokyo-codex", taskReference: "actio:task-1",
  instruction: "Model a terminal", computeReason: "CPU mesh generation and render", llmReason: "Choose shape and inspect preview", gpuRequired: false };

async function fixture() {
  const root = await mkdtemp(join(tmpdir(), "cc-cloud-runtime-")); roots.push(root);
  const target = cloudTargetFixture(), content = Buffer.from("BLENDER-fixture");
  const submit = vi.fn(async () => ({ state: "submitted" as const, remoteId: "task_1" }));
  // 定時投入の中身を確かめるため、個人契約の停止 (既定) は外す。既定の停止は下の専用テストで確かめる。
  const ports: CloudRuntimePorts = { scheduledLaunchRefusal: () => null, root, targets: async () => [target], repositoryKey: async p => p,
    authorizeTask: vi.fn(async () => {}), preflight: vi.fn(async () => {}),
    adapter: () => ({ provider: "codex-cloud", submit }), env: { TEST_ACCESS: "test", TEST_SECRET: "test" },
    now: () => Date.parse(target.verifiedAt), collect: vi.fn(async () => ({
      manifest: { version: 1, status: "completed", attemptId: input.attemptId, sourceRevision: target.sourceRevision,
        artifacts: [{ name: "scene.blend", bytes: content.length, sha256: createHash("sha256").update(content).digest("hex") }] },
      received: new Map([["scene.blend", content]]),
    })),
  };
  return { runtime: new CloudWorkRuntime(ports), ports, submit, target, content, root };
}

describe("integrated cloud work runtime", () => {
  it("個人契約では定時のクラウド投入を断る (spec/feature/personal-contract-auto-stop.md)", async () => {
    const f = await fixture();
    delete f.ports.scheduledLaunchRefusal;
    f.target.transferMode = "git";
    f.target.git = { publicHost: "git.example.com", accessHeaderEnv: "ACCESS", accessHeaderName: "X-Access" };
    f.ports.env.ACCESS = "test";
    await expect(f.runtime.submitKaizen(scope, input, () => true, "kaizen-daily")).rejects.toThrow(CLOUD_PERSONAL_CONTRACT_REFUSED);
    expect(f.submit).not.toHaveBeenCalled();
  });
  it.each(["self-automation", "other"] as const)("個人契約ではバッチの kick・セッション経由 (%s) の投入を断る", async (origin) => {
    const f = await fixture();
    await expect(f.runtime.submit(scope, input, origin)).rejects.toThrow(CLOUD_PERSONAL_CONTRACT_REFUSED);
    expect(f.submit).not.toHaveBeenCalled();
  });
  it.each(["kaizen-daily", "deps-sweep-daily"] as const)("limits the %s exception to configured HQ Codex Git targets", async (origin) => {
    const f = await fixture();
    expect(await f.runtime.kaizenTarget(scope)).toBeNull();
    await expect(f.runtime.submitKaizen(scope, input, () => true, origin)).rejects.toThrow("cloud_target_not_found");
    f.target.transferMode = "git";
    f.target.git = { publicHost: "git.example.com", accessHeaderEnv: "ACCESS", accessHeaderName: "X-Access" };
    f.ports.env.ACCESS = "test";
    expect(await f.runtime.kaizenTarget(scope)).toBe(input.targetId);
    await expect(f.runtime.submitKaizen(scope, input, () => false, origin)).rejects.toThrow("cloud_kaizen_stopped");
    expect(f.submit).not.toHaveBeenCalled();
    await expect(f.runtime.submitKaizen(scope, input, () => true, origin)).resolves.toMatchObject({ state: "submitted" });
    expect(f.submit).toHaveBeenCalledWith(expect.objectContaining({ eligibilityOrigin: origin,
      eligibility: expect.objectContaining({ computeIntensiveArtifactGeneration: false }) }), expect.any(Function));
    await expect(f.runtime.submit(scope, input, "self")).rejects.toThrow("cloud_attempt_conflict");
    expect(f.submit).toHaveBeenCalledOnce();
  });
  it("freezes per-run work and rejects changed work under the same attempt ID", async () => {
    const f = await fixture();
    const { sourceRevision, repositoryBytes, expectedNames, maxArtifactBytes, preparationEvidence, verifiedAt, ...environment } = f.target;
    f.ports.targets = async () => [environment];
    const work = { sourceRevision, repositoryBytes, expectedNames, maxArtifactBytes, preparationEvidence, verifiedAt };
    await f.runtime.submit(scope, { ...input, work }, "self");
    await expect(f.runtime.submit(scope, { ...input, work: { ...work, expectedNames: ["different.png"] } }, "self")).rejects.toThrow("cloud_attempt_conflict");
    expect(await f.runtime.collect(scope, input.attemptId)).toMatchObject({ state: "artifacts_verified" });
    expect(f.submit).toHaveBeenCalledOnce();
  });
  it("routes Git collection to review without invoking S3 or claiming artifacts accepted", async () => {
    const f = await fixture();
    f.target.transferMode = "git";
    f.target.git = { publicHost: "git.example.com", accessHeaderEnv: "ACCESS", accessHeaderName: "X-Access" };
    f.ports.env.ACCESS = "test";
    f.ports.collectGit = vi.fn(async () => ({ state: "review_submitted", oid: "b".repeat(40) }));
    await f.runtime.submit(scope, input, "self");
    expect(await f.runtime.collect(scope, input.attemptId)).toMatchObject({ state: "review_submitted", transferMode: "git" });
    await f.runtime.collect(scope, input.attemptId);
    expect(f.ports.collectGit).toHaveBeenCalledOnce();
    expect(f.ports.collect).not.toHaveBeenCalled();
    await expect(f.runtime.download(scope, input.attemptId, "scene.blend")).rejects.toThrow();
  });
  it("verifies Drive outputs before Git promotion and serves them beside the review receipt", async () => {
    const f = await fixture();
    f.target.transferMode = "git";
    f.target.storage = undefined;
    f.target.git = { publicHost: "git.example.com", accessHeaderEnv: "ACCESS", accessHeaderName: "X-Access" };
    f.target.drive = { folderId: "folder_0123456789", clientIdEnv: "G_ID", clientSecretEnv: "G_SECRET", refreshTokenEnv: "G_REFRESH" };
    f.target.expectedNames = ["model.py"];
    f.target.driveExpectedNames = ["scene.blend"];
    Object.assign(f.ports.env, { ACCESS: "test", G_ID: "i", G_SECRET: "s", G_REFRESH: "r" });
    const order: string[] = [];
    const collect = f.ports.collect;
    f.ports.collect = vi.fn(async (target, attemptId) => { order.push("drive"); return collect(target, attemptId); });
    f.ports.collectGit = vi.fn(async () => { order.push("git"); return { state: "review_submitted", oid: "b".repeat(40) }; });
    await f.runtime.submit(scope, input, "self");
    expect(await f.runtime.collect(scope, input.attemptId)).toMatchObject({ state: "review_submitted", transferMode: "git" });
    expect(order).toEqual(["drive", "git"]);
    expect((await f.runtime.download(scope, input.attemptId, "scene.blend")).equals(f.content)).toBe(true);
  });
  it("does not submit Git for review when Drive verification fails", async () => {
    const f = await fixture();
    Object.assign(f.target, { transferMode: "git", storage: undefined, expectedNames: ["model.py"], driveExpectedNames: ["scene.blend"],
      git: { publicHost: "git.example.com", accessHeaderEnv: "ACCESS", accessHeaderName: "X-Access" },
      drive: { folderId: "folder_0123456789", clientIdEnv: "G_ID", clientSecretEnv: "G_SECRET", refreshTokenEnv: "G_REFRESH" } });
    Object.assign(f.ports.env, { ACCESS: "test", G_ID: "i", G_SECRET: "s", G_REFRESH: "r" });
    f.ports.collect = vi.fn(async () => ({ manifest: { version: 1 }, received: new Map() }));
    f.ports.collectGit = vi.fn(async () => ({ state: "review_submitted" }));
    await f.runtime.submit(scope, input, "self");
    await expect(f.runtime.collect(scope, input.attemptId)).rejects.toThrow("invalid_cloud_artifact_manifest");
    expect(f.ports.collectGit).not.toHaveBeenCalled();
  });
  it("submits once, survives reconstruction, collects and serves verified bytes", async () => {
    const f = await fixture();
    expect(await f.runtime.submit(scope, input, "self")).toMatchObject({ state: "submitted" });
    const restarted = new CloudWorkRuntime(f.ports);
    expect(await restarted.submit(scope, input, "self")).toMatchObject({ state: "submitted" });
    expect(f.submit).toHaveBeenCalledTimes(1);
    await expect(restarted.download(scope, input.attemptId, "scene.blend")).rejects.toThrow();
    expect(await restarted.collect(scope, input.attemptId)).toMatchObject({ state: "artifacts_verified" });
    expect(await restarted.download(scope, input.attemptId, "scene.blend")).toEqual(f.content);
    expect(await restarted.list(scope)).toHaveLength(1);
    await restarted.collect(scope, input.attemptId);
    expect(f.ports.collect).toHaveBeenCalledTimes(1);
  });
  it("isolates company and repository scopes", async () => {
    const f = await fixture();
    await f.runtime.submit(scope, input, "self");
    for (const wrong of [{ ...scope, repositoryKey: "other" }, { ...scope, subsidiaryId: "other-company" }]) {
      expect(await f.runtime.availability(wrong)).toEqual([]);
      await expect(f.runtime.status(wrong, input.attemptId)).rejects.toThrow();
      await expect(f.runtime.submit(wrong, input, "self")).rejects.toThrow();
    }
    expect(f.submit).toHaveBeenCalledTimes(1);
  });
  it("prevents submission after task authorization or preflight failure", async () => {
    const f = await fixture();
    vi.mocked(f.ports.authorizeTask).mockRejectedValueOnce(new Error("out of scope"));
    await expect(f.runtime.submit(scope, input, "self")).rejects.toThrow();
    vi.mocked(f.ports.preflight).mockRejectedValueOnce(new Error("unpublished"));
    await expect(f.runtime.submit(scope, input, "self")).rejects.toThrow();
    expect(f.submit).not.toHaveBeenCalled();
  });
  it("retains unknown receipts and reconciles without resubmitting", async () => {
    const f = await fixture();
    f.submit.mockRejectedValue(new Error("lost response"));
    expect(await f.runtime.submit(scope, input, "self")).toMatchObject({ state: "submission_unknown" });
    expect(await f.runtime.reconcile(scope, input.attemptId, "task_observed")).toMatchObject({
      state: "submission_unknown", reconciliation: { remoteId: "task_observed", source: "operator_observation" } });
    await f.runtime.submit(scope, input, "self");
    expect(f.submit).toHaveBeenCalledTimes(1);
    await expect(f.runtime.submit(scope, { ...input, instruction: "different" }, "self")).rejects.toThrow("cloud_attempt_conflict");
  });
  it("never serves corrupt or cross-attempt artifacts", async () => {
    const f = await fixture();
    await f.runtime.submit(scope, input, "self");
    vi.mocked(f.ports.collect).mockResolvedValue({ manifest: { attemptId: "other" }, received: new Map() });
    await expect(f.runtime.collect(scope, input.attemptId)).rejects.toThrow();
    await expect(f.runtime.download(scope, input.attemptId, "scene.blend")).rejects.toThrow();
  });
  it("rejects malformed journal records at the batch observation boundary", async () => {
    const f = await fixture();
    await f.runtime.submit(scope, input, "self");
    const scopeKey = createHash("sha256").update(JSON.stringify([scope.repositoryKey, scope.subsidiaryId])).digest("hex");
    await writeFile(join(f.root, scopeKey, `${input.attemptId}.receipt.json`), JSON.stringify({ state: "submitted", remoteId: { secret: true } }), "utf8");
    await expect(f.runtime.attemptJournal(scope, input.attemptId)).rejects.toThrow("cloud_journal_incomplete");
  });
});
