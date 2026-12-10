import Database from "better-sqlite3";
import { testDbPort } from "./helpers/db.js";
import { Hono } from "hono";
import { describe, expect, it, vi } from "vitest";
import { choresRouter } from "../src/api/chores.js";
import { ChoresService } from "../src/chores/service.js";
import { ChoresRepository } from "../src/chores/repository.js";
import { choreCard } from "../src/discord/chores.js";
describe("chore request to result to continuation", () => {
  it("uses one durable run across HTTP acceptance, Discord result and competing choices", async () => {
    const db = new Database(":memory:");
    let sequence = 0;
    const launch = vi.fn(async () => ({ ok: true as const }));
    const service = new ChoresService(await ChoresRepository.open(testDbPort(db)), { now: () => 1, id: () => String(++sequence), cwd: id => `/chores/${id}`,
      isBlocked: () => false, execute: async () => ({ ok: true, output: "保存された結果", error: null }), continue: launch, logError: () => {}, launchRefusal: () => null });
    // 押した人は持ち主 (Continue は持ち主の操作として起動する。personal-contract-auto-stop.md)。
    const app = new Hono().route("/v1/chores", choresRouter(service, { internalActorToken: "internal", inputAuthority: (_platform, id) => id === "11111" ? "owner" : "other" }));
    const post = (path: string, body: unknown) => app.request(`/v1/chores${path}`, { method: "POST", headers: { "content-type": "application/json", "x-concordia-internal-token": "internal" }, body: JSON.stringify(body) });
    try {
      // v5 で HTTP の新規受付は 410。処理中の雑務 (受付済みの run) は従来どおり完了・Continue まで扱う。
      expect((await post("", { request_key: "discord:1:2", provider: "claude", prompt: "整理して" })).status).toBe(410);
      const run = await service.submit("discord:1:2", "整理して", "claude");
      await service.tick();
      // Let the injected CLI promise persist its result, without timers/processes.
      await Promise.resolve(); await Promise.resolve();
      const result = (await service.repo.find(run.id))!;
      expect(choreCard(result).content).toContain("保存された結果");
      const [first, second] = await Promise.all([post(`/${run.id}/choice`, { action: "continue", requester_discord_user_id: "11111" }), post(`/${run.id}/choice`, { action: "continue", requester_discord_user_id: "11111" })]);
      expect(first.status).toBe(200); expect(second.status).toBe(200);
      expect(launch).toHaveBeenCalledTimes(1);
      expect((await service.repo.find(run.id))?.status).toBe("continued");
    } finally { await service.stop(); db.close(); }
  });
});
