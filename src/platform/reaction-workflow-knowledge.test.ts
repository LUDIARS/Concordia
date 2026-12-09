import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterAll, beforeAll, describe, expect, it, vi } from "vitest";
import { makeTestApp } from "../../tests/helpers/test-app.js";
import { authorizeStaffCapability } from "../staff/capability-authorization.js";
import type { InputAuthority } from "../staff/owner-principal.js";
import {
  classifyReactionWorkflow,
  readCustomWorkflows,
  ReactionWorkflowRunner,
} from "./reaction-workflow.js";
import { isKnowledgeIntakeEmoji } from "./reaction-workflow-knowledge.js";

describe("📚 is reserved for the knowledge flow (SPEC-RWF-KNOWLEDGE-RESERVED)", () => {
  let temp = "";
  let customWorkflowsPath = "";

  beforeAll(async () => {
    temp = await mkdtemp(join(tmpdir(), "knowledge-rwf-"));
    customWorkflowsPath = join(temp, "custom-reaction-workflows.json");
    // 手編集で入った割り当て (スキル・自由プロンプト) があっても使わない。
    await writeFile(customWorkflowsPath, JSON.stringify([
      { kind: "skill", emoji: "📚", skill: "memoria-note", mode: "headless", action: "memoria-note" },
      { emoji: "📚️", label: "mine", prompt: "custom prompt" },
      { emoji: "🔥", label: "kept", prompt: "other prompt" },
    ]), "utf-8");
  });
  afterAll(async () => { await rm(temp, { recursive: true, force: true }); });

  it("recognises the emoji with and without a variation selector", () => {
    expect(isKnowledgeIntakeEmoji("📚")).toBe(true);
    expect(isKnowledgeIntakeEmoji("📚️")).toBe(true);
    expect(isKnowledgeIntakeEmoji("📖")).toBe(false);
  });

  it("is never an action, even with a settings override", () => {
    expect(classifyReactionWorkflow("📚")).toBeNull();
    expect(classifyReactionWorkflow("📚", { "📚": "start-impl" })).toBeNull();
  });

  it("drops stored assignments", async () => {
    expect((await readCustomWorkflows(customWorkflowsPath)).map((entry) => entry.emoji)).toEqual(["🔥"]);
  });

  it("runs nothing in the reaction workflow", async () => {
    const runHeadless = vi.fn(async () => ({ ok: true, exit_code: 0, stdout: "", stderr: "", duration_ms: 1 }));
    const emitInject = vi.fn();
    const onAccept = vi.fn();
    const onResult = vi.fn();
    const runner = new ReactionWorkflowRunner({
      runHeadless, emitInject, workspaceRoot: temp, customWorkflowsPath, enabled: true,
      hasCapability: () => true, customMappings: () => ({ "📚": "start-impl" }),
      log: { info: () => {}, warn: () => {} },
    });
    await runner.handle({
      dedupeKey: "m1", emoji: "📚", userId: "u1", messageText: "https://example.org/a",
      authorLabel: "a", repoPath: null, sessionActive: true, sessionId: "s1",
    }, onAccept, onResult);
    expect(runHeadless).not.toHaveBeenCalled();
    expect(emitInject).not.toHaveBeenCalled();
    expect(onAccept).not.toHaveBeenCalled();
    expect(onResult).not.toHaveBeenCalled();
  });

  it.each([
    ["/v1/admin/reaction-mappings", { emoji: "📚", action: "memoria-note" }],
    ["/v1/admin/reaction-skill-workflows", { emoji: "📚", skill: "memoria-note", mode: "inject" }],
  ])("rejects PUT %s %j", async (path, body) => {
    const response = await (await makeTestApp()).app.request(path, {
      method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify(body),
    });
    expect(response.status).toBe(400);
    expect(await response.json()).toEqual({ error: "body.emoji is reserved for the knowledge flow" });
  });

  it("lets only the owner start the intake, whatever the role", async () => {
    const allowed = async (authority: InputAuthority, role: "staff" | "manager" | "executive" | null) =>
      (await authorizeStaffCapability({ roleOf: async () => role }, () => authority, "discord", "u", "knowledge_intake")).allowed;
    expect(await Promise.all([allowed("owner", null), allowed("owner", "staff"), allowed("owner", "executive")])).toEqual([true, true, true]);
    expect(await Promise.all([allowed("trusted", "executive"), allowed("other", "manager"), allowed("other", "executive")])).toEqual([false, false, false]);
  });
});
