import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { Hono } from "hono";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { delegationRouter } from "../api/delegation.js";
import { seedSessionContract } from "../contract/seed-rules.js";
import { saveContract } from "../contract/store.js";
import { DelegationRepo } from "../db/delegation-repo.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { DelegationService } from "./service.js";
import { INITIAL_CLAUDE_ROLE_MODELS } from "../model-catalog/role-policy.js";

const roles = {
  claude: { opus: "claude-opus-next", sonnet: "claude-sonnet-next", haiku: "claude-haiku-next", fable: "claude-fable-next" },
  codex: { sol: "gpt-next-sol", astra: "gpt-next-astra", luna: "gpt-next-luna" },
  gemini: { neon: "gemini-next-neon" },
  grok: { grok: "grok-5.1" },
};

describe("DelegationService role-named templates", async () => {
  let repo: DelegationRepo;
  let sessions: SessionsRepo;
  let promptsDir: string;
  const spawnCalls: Array<{ provider: string; args?: string[] }> = [];
  const service = (withMap = true) => new DelegationService({ refuseLaunch: () => null,
    repo, promptsDir, siteId: () => "test-site", ...(withMap ? { roleMap: async () => roles } : {}),
    spawn: (req) => { spawnCalls.push(req); return { ok: true, pid: 1, command: ["stub"] }; },
  });

  beforeEach(() => {
    const db = testDbPort(makeTestDb());
    repo = new DelegationRepo(db);
    sessions = new SessionsRepo(db);
    promptsDir = mkdtempSync(join(tmpdir(), "deleg-role-"));
    spawnCalls.length = 0;
  });
  afterEach(() => rmSync(promptsDir, { recursive: true, force: true }));

  const create = async (call_name: string, target_provider: "claude" | "codex" | "grok", model: string | null) =>
    await repo.createTemplate({ call_name, title: call_name, target_provider, model, prompt_template: "go", input_schema: [] });

  it("resolves the role name to the role map ID and records it as effective_model", async () => {
    await create("role-sonnet", "claude", "sonnet");
    const result = await service().invoke({ call_name: "role-sonnet", args: {} });
    expect(result.ok).toBe(true);
    if (!result.ok) return;
    expect(result.run.effective_model).toBe("claude-sonnet-next");
    expect(spawnCalls[0]?.args?.slice(0, 2)).toEqual(["--model", "claude-sonnet-next"]);
  });

  it.each(["sonnet", null])("launches Sonnet with an Opus parent contract (base model %s)", async (baseModel) => {
    const template = await create("sonnet", "claude", baseModel);
    if (baseModel === null) {
      await repo.upsertTemplateOverride({
        template_id: template.id, scope_kind: "site", scope_key: "test-site",
        patch_json: JSON.stringify({ model: "sonnet" }),
      });
    }
    const parentId = "opus-parent";
    await sessions.insertSession({
      id: parentId, provider: "claude-code", host: "test", started_at: 1, last_seen_at: 1,
      repo_path: promptsDir, repo_origin: null, branch: null, transcript_path: null, active_repos: [],
      metadata: JSON.stringify({ model: "claude-opus-5-5", effort: "medium" }),
    });
    const parent = (await sessions.findSession(parentId))!;
    const contract = seedSessionContract(parent, "delegate work", "discord:1");
    await saveContract(sessions, parentId, contract, "seed");
    const app = new Hono();
    app.route("/v1/delegation", delegationRouter({ repo, sessions, service: service() }));

    const response = await app.request("/v1/delegation/invoke", {
      method: "POST", headers: { "content-type": "application/json" },
      body: JSON.stringify({ call_name: "sonnet", args: {}, parent_session_id: parentId, worktree: false }),
    });
    expect(response.status).toBe(200);
    expect(await response.json()).toMatchObject({ run: { effective_model: "claude-sonnet-next" } });
    expect(spawnCalls[0]?.args?.slice(0, 2)).toEqual(["--model", "claude-sonnet-next"]);
  });

  it("resolves a role given as a one-shot override as well", async () => {
    await create("role-codex", "codex", "gpt-explicit-sol");
    const result = await service().invoke({ call_name: "role-codex", args: {}, overrides: { model: "luna" } });
    expect(result.ok && result.run.effective_model).toBe("gpt-next-luna");
  });

  it("passes the catalog-selected Grok model and requested effort through delegation", async () => {
    await create("role-grok", "grok", "grok");
    const result = await service().invoke({
      call_name: "role-grok", args: {}, overrides: { reasoning_effort: "xhigh" },
    });
    expect(result.ok && result.run.effective_model).toBe("grok-5.1");
    expect(spawnCalls[0]).toMatchObject({
      provider: "grok", args: ["--model", "grok-5.1", "--reasoning-effort", "xhigh"],
    });
  });

  it("keeps an explicit model ID unchanged", async () => {
    await create("explicit", "claude", "claude-pinned-1");
    const result = await service().invoke({ call_name: "explicit", args: {} });
    expect(result.ok && result.run.effective_model).toBe("claude-pinned-1");
  });

  it("refuses to spawn when the role cannot be resolved for the provider", async () => {
    await create("wrong-family", "claude", "sol");
    const result = await service().invoke({ call_name: "wrong-family", args: {} });
    expect(result).toMatchObject({ ok: false, error: expect.stringContaining("delegation_model_role_unresolved:sol") });
    expect(spawnCalls).toHaveLength(0);
  });

  it("falls back to the role-policy initial values when no role map is injected", async () => {
    await create("no-map", "claude", "opus");
    const result = await service(false).invoke({ call_name: "no-map", args: {} });
    expect(result.ok && result.run.effective_model).toBe(INITIAL_CLAUDE_ROLE_MODELS.opus);
  });
});
