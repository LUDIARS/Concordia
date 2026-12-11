import { describe, expect, it } from "vitest";
import { Hono } from "hono";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { DelegationRepo } from "../src/db/delegation-repo.js";
import { SessionsRepo } from "../src/db/sessions-repo.js";
import { DelegationService } from "../src/delegation/service.js";
import { delegationRouter } from "../src/api/delegation.js";
import { PERSONAL_CONTRACT_REFUSED, personalContractDelegationGate } from "../src/personal-contract/launch-origin.js";

// spec/feature/personal-contract-auto-stop.md: HTTP の委託 API は body の自己申告 (origin / triggered_by) を使わない。
// 親が持ち主本人のセッションなら個人の依頼として self、それ以外は self-automation で個人契約では起動しない。
async function makeApp() {
  const db = makeTestDb();
  const repo = new DelegationRepo(testDbPort(db));
  const sessions = new SessionsRepo(testDbPort(db));
  const spawned: unknown[] = [];
  const service = new DelegationService({
    refuseLaunch: personalContractDelegationGate, repo,
    spawn: (req) => { spawned.push(req); return { ok: true, pid: 1, command: [] }; },
  });
  await repo.createTemplate({ call_name: "echo", title: "echo", target_provider: "claude", prompt_template: "${msg}" });
  const app = new Hono();
  app.route("/v1/delegation", delegationRouter({ repo, service, sessions }));
  return { app, spawned, service, sessions };
}

async function addParent(sessions: SessionsRepo, id: string, metadata: Record<string, unknown> | null) {
  await sessions.insertSession({
    id, provider: "claude-code", repo_path: "C:/work/parent", repo_origin: null, branch: "main", host: "host",
    started_at: 1, last_seen_at: 1, transcript_path: null, metadata: metadata ? JSON.stringify(metadata) : null,
  });
}

function invokeFrom(app: Hono, parent: string, extra: Record<string, unknown> = {}) {
  return app.request("/v1/delegation/invoke", {
    method: "POST",
    headers: { "content-type": "application/json", "x-concordia-session-id": parent },
    body: JSON.stringify({ call_name: "echo", args: { msg: "x" }, spawn: true, ...extra }),
  });
}

describe("POST /v1/delegation/invoke (個人契約)", () => {
  it("body が origin=self や web-spawn を名乗っても起動しない", async () => {
    const { app, spawned } = await makeApp();
    const res = await app.request("/v1/delegation/invoke", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ call_name: "echo", args: { msg: "x" }, origin: "self", triggered_by: "web-spawn", spawn: true }),
    });
    expect(res.status).toBe(400);
    const json = (await res.json()) as { error: string };
    expect(json.error).toContain(PERSONAL_CONTRACT_REFUSED);
    expect(json.error).toContain("origin=self-automation");
    expect(spawned).toHaveLength(0);
  });

  it("持ち主本人のセッション (個人の依頼) からの委託は self で起動する", async () => {
    const { app, spawned, sessions } = await makeApp();
    await addParent(sessions, "owner-manual", null);
    await addParent(sessions, "owner-spawned", { launch_origin: "self" });
    for (const parent of ["owner-manual", "owner-spawned"]) {
      const res = await invokeFrom(app, parent);
      expect(res.status).toBeLessThan(300);
    }
    expect(spawned).toHaveLength(2);
  });

  it("無人起動・子会社の親からの委託や子会社を名乗る委託は起動しない", async () => {
    const { app, spawned, sessions } = await makeApp();
    await addParent(sessions, "auto-parent", { launch_origin: "self-automation" });
    await addParent(sessions, "sub-parent", { subsidiary_id: "sub-1" });
    await addParent(sessions, "owner-manual", null);
    for (const [parent, extra] of [["auto-parent", {}], ["sub-parent", {}], ["owner-manual", { subsidiary_id: "sub-1" }]] as const) {
      const res = await invokeFrom(app, parent, extra);
      expect(res.status).toBeGreaterThanOrEqual(400);
    }
    expect(spawned).toHaveLength(0);
  });

  it("prompt を作るだけ (spawn:false) は今のとおり通す", async () => {
    const { app, spawned } = await makeApp();
    const res = await app.request("/v1/delegation/invoke", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ call_name: "echo", args: { msg: "x" }, spawn: false }),
    });
    expect(res.status).toBeLessThan(300);
    expect(spawned).toHaveLength(0);
  });

  it("持ち主本人の直接の操作 (コードが origin=self を付けた起動) は通る", async () => {
    const { service, spawned } = await makeApp();
    const result = await service.invoke({ origin: "self", call_name: "echo", args: { msg: "x" }, triggered_by: "web-spawn" });
    expect(result.ok).toBe(true);
    expect(spawned).toHaveLength(1);
  });
});
