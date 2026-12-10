import Database from "better-sqlite3";
import { testDbPort } from "../../tests/helpers/db.js";
import { afterEach, describe, expect, it, vi } from "vitest";
import { ChoresRepository } from "./repository.js";
import { ChoresService, type ChorePorts } from "./service.js";

const databases: Database.Database[] = [];
afterEach(() => { for (const db of databases.splice(0)) db.close(); });
async function setup(overrides: Partial<ChorePorts> = {}) {
  const db = new Database(":memory:"); databases.push(db);
  const repo = await ChoresRepository.open(testDbPort(db));
  let sequence = 0;
  const ports: ChorePorts = { now: () => 1000, id: () => `id-${++sequence}`, cwd: id => `/chores/${id}`,
    isBlocked: () => false, execute: vi.fn(async () => ({ ok: true, output: "完了", error: null })),
    continue: vi.fn(async () => ({ ok: true as const })), logError: vi.fn(), launchRefusal: () => null, ...overrides };
  return { repo, ports, service: new ChoresService(repo, ports) };
}
describe("chore acceptance and continuation", () => {
  it("deduplicates replayed messages and rejects changed input under the same key", async () => {
    const { service } = await setup();
    const a = await service.submit("discord:message", "依頼", "claude");
    expect((await service.submit("discord:message", "依頼", "claude")).id).toBe(a.id);
    await expect(service.submit("discord:message", "別依頼", "claude")).rejects.toThrow();
  });
  it("persists results before exposing choices and only invokes one CLI", async () => {
    const { service, repo, ports } = await setup();
    const row = await service.submit("a", "依頼", "claude");
    await service.tick(); await service.tick();
    await service.stop();
    expect(ports.execute).toHaveBeenCalledTimes(1);
    expect(await repo.find(row.id)).toMatchObject({ status: "succeeded", output: "完了" });
    expect(await repo.undelivered()).toHaveLength(1);
  });
  it("claims Continue before awaiting spawn; repeated clicks cannot create another session", async () => {
    let finish!: (value: { ok: true }) => void;
    const { service, repo, ports } = await setup({ continue: vi.fn(() => new Promise<{ ok: true }>(resolve => { finish = resolve; })) });
    const row = await service.submit("a", "依頼", "codex");
    await repo.transition(row, "succeeded", 1001, { output: "成果" });
    const first = service.choose(row.id, "continue", "self");
    await vi.waitFor(() => expect(ports.continue).toHaveBeenCalledTimes(1));
    expect((await service.choose(row.id, "continue", "self")).status).toBe("continuing");
    expect((await service.choose(row.id, "ok", "self")).status).toBe("continuing");
    finish({ ok: true });
    expect((await first).status).toBe("continued");
    expect(ports.continue).toHaveBeenCalledTimes(1);
  });
  it("does not replay unknown spawn outcomes", async () => {
    const { service, repo, ports } = await setup({ continue: vi.fn(async () => { throw new Error("response lost"); }) });
    const row = await service.submit("a", "依頼", "claude");
    await repo.transition(row, "succeeded", 1001);
    expect((await service.choose(row.id, "continue", "self")).status).toBe("continuing");
    await service.choose(row.id, "continue", "self");
    expect(ports.continue).toHaveBeenCalledTimes(1);
  });
  it("allows retry only after a definite launch failure", async () => {
    const { service, repo } = await setup({ continue: async () => ({ ok: false, error: "launcher missing" }) });
    const row = await service.submit("a", "依頼", "claude");
    await repo.transition(row, "failed", 1001);
    expect(await service.choose(row.id, "continue", "self")).toMatchObject({ status: "failed", spawn_id: null, error: "launcher missing" });
  });
  it("OK closes without spawning, blocks new submissions at the cost limit", async () => {
    let blocked = false;
    const { service, repo, ports } = await setup({ isBlocked: () => blocked });
    const row = await service.submit("a", "依頼", "claude");
    await repo.transition(row, "succeeded", 1001);
    blocked = true;
    await expect(service.submit("b", "別依頼", "claude")).rejects.toThrow();
    await expect(service.choose(row.id, "continue", "self")).rejects.toThrow();
    expect((await service.choose(row.id, "ok", "self")).status).toBe("acknowledged");
    expect(ports.continue).not.toHaveBeenCalled();
  });
  it("個人契約ではキューに残った雑務を CLI を起動せずに失敗にする (personal-contract-auto-stop.md)", async () => {
    const { service, repo, ports } = await setup({ launchRefusal: (origin) => origin === "self" ? null : `refused:${origin}` });
    const row = await service.submit("a", "依頼", "claude");
    await service.tick();
    await service.stop();
    expect(ports.execute).not.toHaveBeenCalled();
    expect(await repo.find(row.id)).toMatchObject({ status: "failed", error: "refused:other" });
  });
  it("個人契約では持ち主でない人の Continue で起動しない", async () => {
    const { service, repo, ports } = await setup({ launchRefusal: (origin) => origin === "self" ? null : `refused:${origin}` });
    const row = await service.submit("a", "依頼", "claude");
    await repo.transition(row, "succeeded", 1001);
    await expect(service.choose(row.id, "continue", "other")).rejects.toThrow("refused:other");
    expect(ports.continue).not.toHaveBeenCalled();
    expect((await repo.find(row.id))?.status).toBe("succeeded");
    expect((await service.choose(row.id, "continue", "self")).status).toBe("continued");
    expect(ports.continue).toHaveBeenCalledWith(expect.anything(), "self");
  });
  it("preserves interrupted runs instead of replaying them after restart", async () => {
    const { service, repo } = await setup();
    const row = await service.submit("a", "依頼", "claude");
    expect((await repo.claim(1000))?.id).toBe(row.id);
    expect(await repo.claim(2000)).toBeNull();
    await repo.expireBefore(2000, 999999);
    expect((await repo.find(row.id))?.status).toBe("interrupted");
    expect(await repo.claim(1000000)).toBeNull();
  });
  it("old delivery receipts cannot hide a newer human choice", async () => {
    const { service, repo } = await setup();
    const row = await service.submit("a", "依頼", "claude");
    const done = (await repo.transition(row, "succeeded", 1001))!;
    await service.choose(row.id, "ok", "self");
    await repo.delivered(row.id, done.revision, "123");
    expect(await repo.undelivered()).toHaveLength(1);
  });
  it("bounds the queue before more processes are started", async () => {
    const { service } = await setup();
    for (let i = 0; i < 20; i++) await service.submit(String(i), "依頼", "claude");
    await expect(service.submit("overflow", "依頼", "claude")).rejects.toThrow(/満杯/);
  });
});
