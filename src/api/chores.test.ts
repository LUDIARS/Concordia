import Database from "better-sqlite3";
import { testDbPort } from "../../tests/helpers/db.js";
import { afterEach, describe, expect, it } from "vitest";
import { choresRouter } from "./chores.js";
import { ChoresRepository } from "../chores/repository.js";
import { ChoresService } from "../chores/service.js";
const dbs: Database.Database[] = [];
afterEach(() => { dbs.splice(0).forEach(db => db.close()); });
async function setup() {
  const db = new Database(":memory:"); dbs.push(db);
  const repo = await ChoresRepository.open(testDbPort(db));
  let id = 0;
  const service = new ChoresService(repo, { now: () => 1, id: () => String(++id), cwd: id => `/chores/${id}`,
    isBlocked: () => false, execute: async () => ({ ok: true, output: "done", error: null }),
    continue: async () => ({ ok: true }), logError: () => {}, launchRefusal: (origin) => origin === "self" ? null : `refused:${origin}` });
  const app = choresRouter(service, { adminActorToken: "owner-token", internalActorToken: "internal", inputAuthority: (_platform, id) => id === "11111" ? "owner" : "other" });
  // Discord の Bot の要求 (内部トークン付き)。押した人の ID はこれを付けた要求からだけ受ける。
  const botHeaders = { "content-type": "application/json", "x-concordia-internal-token": "internal" };
  return { app, repo, service, post: (path: string, body: unknown, headers: Record<string, string> = botHeaders) => app.request(path, { method: "POST", headers, body: JSON.stringify(body) }) };
}
describe("chores HTTP", () => {
  it("retires new intake with 410 and points to the desk (Cc v5)", async () => {
    const { app, post } = await setup();
    const response = await post("/", { request_key: "same", provider: "codex", prompt: "依頼" });
    expect(response.status).toBe(410);
    expect((await response.json()).error).toBe("chores_retired_use_desk");
    const list = await (await app.request("/")).json();
    expect(list.runs).toHaveLength(0);
  });
  it("rejects unknown choices", async () => {
    const { post } = await setup();
    expect((await post("/missing/choice", { action: "continue", requester_discord_user_id: "11111" })).status).toBe(409);
    expect((await post("/missing/choice", { action: "anything" })).status).toBe(400);
  });
  it("Continue は持ち主の操作のときだけ起動する (personal-contract-auto-stop.md)", async () => {
    const { post, repo, service } = await setup();
    const run = await service.submit("a", "依頼", "claude");
    await repo.transition((await repo.find(run.id))!, "succeeded", 2);
    // 押した人が分からない要求は管理トークンを求める (WebUI が入力を求め直せる)。
    const anonymous = await post(`/${run.id}/choice`, { action: "continue" }, { "content-type": "application/json" });
    expect(anonymous.status).toBe(401);
    expect((await anonymous.json()).error).toBe("admin_token_required");
    // 内部トークンの無い要求は、持ち主の ID を名乗っても受けない。
    const unsigned = await post(`/${run.id}/choice`, { action: "continue", requester_discord_user_id: "11111" }, { "content-type": "application/json" });
    expect(unsigned.status).toBe(403);
    expect((await unsigned.json()).error).toBe("internal_actor_token_required");
    // 持ち主でない人の Continue は断る。
    expect((await post(`/${run.id}/choice`, { action: "continue", requester_discord_user_id: "22222" })).status).toBe(403);
    expect((await repo.find(run.id))?.status).toBe("succeeded");
    // 持ち主の Continue は起動する。
    const owner = await post(`/${run.id}/choice`, { action: "continue", requester_discord_user_id: "11111" });
    expect(owner.status).toBe(200);
    expect((await repo.find(run.id))?.status).toBe("continued");
  });
  it("preserves a result until its delivery revision is acknowledged", async () => {
    const { app, post, repo, service } = await setup();
    const run = await service.submit("a", "依頼", "claude");
    const done = (await repo.transition((await repo.find(run.id))!, "succeeded", 2))!;
    expect((await (await app.request("/deliveries")).json()).runs).toHaveLength(1);
    await post(`/${run.id}/delivery`, { revision: done.revision, message_id: "123" });
    expect((await (await app.request("/deliveries")).json()).runs).toHaveLength(0);
  });
});
