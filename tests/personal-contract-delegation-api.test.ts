import { describe, expect, it } from "vitest";
import { Hono } from "hono";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { DelegationRepo } from "../src/db/delegation-repo.js";
import { SessionsRepo } from "../src/db/sessions-repo.js";
import { DelegationService } from "../src/delegation/service.js";
import { delegationRouter } from "../src/api/delegation.js";
import { PERSONAL_CONTRACT_REFUSED, personalContractDelegationGate } from "../src/personal-contract/launch-origin.js";

// spec/feature/personal-contract-auto-stop.md: HTTP の委託 API は人間の操作を確かめられないので、
// body の自己申告 (origin / triggered_by) によらず self-automation として扱い、個人契約では起動しない。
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
  return { app, spawned, service };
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
