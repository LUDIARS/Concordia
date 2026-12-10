import Database from "better-sqlite3";
import { expect, it, vi } from "vitest";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { createAutoLoopStatus } from "../auto-loop/status.js";
import type { Candidate } from "../auto-loop/policy.js";
import { ProjectCodesRepo } from "../db/project-codes-repo.js";
import { applyMigrations } from "../db/schema.js";
import { autoLoopRouter } from "./auto-loop.js";
import { autoLoopEffectiveState } from "../auto-loop/effective-state.js";
import { testDbPort } from "../../tests/helpers/db.js";

const stoppedEffective = async () => autoLoopEffectiveState({
  schedulerRunning: false, personalContractRefusal: "refused", budget: { kind: "verdict", verdict: { ok: true } },
});

it("persists explicit project toggle values and rejects unknown codes or invalid types", async () => {
  const db = new Database(":memory:");
  try {
    applyMigrations(db);
    const projects = new ProjectCodesRepo(testDbPort(db));
    await projects.register({ code: "Cc", project: "Concordia", repoPath: "/cc", repoOrigin: null, addedBy: "test" });
    const makeApp = () => {
      const repository = new AutoLoopRepository(testDbPort(db));
      const status = createAutoLoopStatus({
        repository, projects: () => projects.list(), listCategories: async () => ["運用 / 改善"],
        listTasks: async () => [], limit: () => 3, now: Date.now, warn: vi.fn(),
      });
      return autoLoopRouter(repository, projects, status, stoppedEffective);
    };
    const put = (code: string, enabled: unknown) => makeApp().request(`/${code}`, {
      method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify({ enabled }),
    });
    expect((await put("Other", true)).status).toBe(404);
    expect((await put("Cc", "true")).status).toBe(400);
    expect((await put("Cc", true)).status).toBe(200);
    expect(await (await makeApp().request("/")).json()).toMatchObject({ projects: [{ code: "Cc", project: "Concordia", enabled: true }] });
    expect((await put("Cc", false)).status).toBe(200);
    expect(await (await makeApp().request("/")).json()).toMatchObject({ projects: [{ code: "Cc", project: "Concordia", enabled: false }] });
    const app = makeApp();
    const label = "運用 / 改善";
    const setCategory = (label: string, enabled: boolean) => app.request("/categories/toggle", {
      method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify({ label, enabled }),
    });
    await vi.waitFor(async () => expect((await (await app.request("/")).json()).categoriesState).toBe("ready"));
    expect((await setCategory("不明", true)).status).toBe(404);
    expect(await (await setCategory(label, true)).json()).toEqual({ label, enabled: true });
    expect(await (await makeApp().request("/")).json()).toMatchObject({ categories: [{ label, enabled: true }] });
    expect((await setCategory(label, false)).status).toBe(200);
    expect((await new AutoLoopRepository(testDbPort(db)).enabledCategories()).size).toBe(0);
  } finally { db.close(); }
});

it("persists the stampede mode and reports it with the five-slot limit", async () => {
  const db = new Database(":memory:");
  try {
    const makeApp = () => {
      const repository = new AutoLoopRepository(testDbPort(db));
      const status = createAutoLoopStatus({
        repository, projects: () => [], listCategories: async () => [], listTasks: async () => [],
        limit: async () => await repository.stampede() ? 5 : 3, now: Date.now, warn: vi.fn(),
      });
      return autoLoopRouter(repository, { findByCode: () => null }, status, stoppedEffective);
    };
    const put = (enabled: unknown) => makeApp().request("/mode/stampede", {
      method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify({ enabled }),
    });
    expect(await (await makeApp().request("/")).json()).toMatchObject({ stampede: false, slots: { limit: 3 } });
    expect((await put("yes")).status).toBe(400);
    expect(await (await put(true)).json()).toEqual({ stampede: true });
    expect(await (await makeApp().request("/")).json()).toMatchObject({ stampede: true, slots: { limit: 5 } });
    expect(await (await put(false)).json()).toEqual({ stampede: false });
    expect(await new AutoLoopRepository(testDbPort(db)).stampede()).toBe(false);
  } finally { db.close(); }
});

it("responds within one second on a cold cache while Actio is pending, then reports counts", async () => {
  const db = new Database(":memory:");
  try {
    const repository = new AutoLoopRepository(testDbPort(db));
    await repository.setCategoryEnabled("Label", true);
    let resolveTasks: (items: Candidate[]) => void = () => {};
    let resolveCategories: (items: string[]) => void = () => {};
    const tasks = new Promise<Candidate[]>(resolve => { resolveTasks = resolve; });
    const categories = new Promise<string[]>(resolve => { resolveCategories = resolve; });
    const listTasks = vi.fn(() => tasks);
    const status = createAutoLoopStatus({
      repository, projects: () => [{ code: "Cc", project: "Concordia" }],
      listCategories: () => categories, listTasks, limit: () => 3, now: Date.now, warn: vi.fn(),
    });
    const app = autoLoopRouter(repository, { findByCode: () => null }, status, stoppedEffective);
    const start = performance.now();
    const response = await app.request("/");
    expect(performance.now() - start).toBeLessThan(1000);
    expect(response.headers.get("Cache-Control")).toBe("no-store");
    expect(await response.json()).toMatchObject({
      tasksState: "loading", categoriesState: "loading", slots: { used: 0, limit: 3 }, reportTime: "04:00", timeZone: "Asia/Tokyo",
    });
    await app.request("/");
    expect(listTasks).toHaveBeenCalledTimes(1);
    resolveTasks([{ project: "Cc", reference: "actio:pending", title: "pending", repoPath: "/cc",
      status: "pending", priority: null, createdAt: "2026-12-01", category: "Label, Label" }]);
    resolveCategories(["Label", "Other"]);
    await vi.waitFor(async () => {
      const result = await (await app.request("/")).json();
      expect(result).toMatchObject({
        tasksState: "ready", categoriesState: "ready", totals: { waiting: 1 },
        projects: [{ code: "Cc", enabled: false, counts: { waiting: 1 } }],
        categories: [{ label: "Label", enabled: true, counts: { waiting: 1 } },
          { label: "Other", enabled: false, counts: { waiting: 0 } }],
      });
      expect(result.totals).not.toHaveProperty("completed");
    });
  } finally { db.close(); }
});

it("keeps the last successful category snapshot when Actio stops responding", async () => {
  const db = new Database(":memory:");
  try {
    const repository = new AutoLoopRepository(testDbPort(db));
    const listCategories = vi.fn<() => Promise<string[]>>()
      .mockResolvedValueOnce(["Known"]).mockRejectedValue(new Error("unavailable"));
    let now = 0;
    const status = createAutoLoopStatus({
      repository, projects: () => [], listCategories, listTasks: async () => [],
      limit: () => 3, now: () => now, warn: vi.fn(),
    });
    await vi.waitFor(async () => expect((await status.read()).categoriesState).toBe("ready"));
    now = 15_000;
    await vi.waitFor(async () => expect(await status.read()).toMatchObject({
      categoriesState: "stale", categories: [{ label: "Known" }],
    }));
    expect(listCategories).toHaveBeenCalledTimes(2);
  } finally { db.close(); }
});

it("preserves the project settings and work rows from the original auto-loop schema", async () => {
  const db = new Database(":memory:");
  try {
    db.exec(`
      CREATE TABLE auto_loop_projects (code TEXT PRIMARY KEY);
      INSERT INTO auto_loop_projects VALUES ('Cc');
      CREATE TABLE auto_loop_tasks (
        reference TEXT PRIMARY KEY, project TEXT NOT NULL, title TEXT NOT NULL, version TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, runId TEXT UNIQUE, questionId INTEGER, attempt INTEGER NOT NULL,
        clarification TEXT
      );
      INSERT INTO auto_loop_tasks (reference,project,title,version,phase,detail,attempt)
        VALUES ('actio:old','Cc','Old','v1','implemented','proof',1);
    `);
    const repository = new AutoLoopRepository(testDbPort(db));
    expect(await repository.enabled()).toEqual(new Set(["Cc"]));
    expect((await repository.enabledCategories()).size).toBe(0);
    expect(await repository.task("actio:old")).toMatchObject({ detail: "proof", category: null });
  } finally { db.close(); }
});

it("reports the effective state (OFF and why) next to the saved toggles", async () => {
  const db = new Database(":memory:");
  try {
    applyMigrations(db);
    const projects = new ProjectCodesRepo(testDbPort(db));
    await projects.register({ code: "Cc", project: "Concordia", repoPath: "/cc", repoOrigin: null, addedBy: "test" });
    const repository = new AutoLoopRepository(testDbPort(db));
    await repository.setEnabled("Cc", true);
    const status = createAutoLoopStatus({
      repository, projects: () => projects.list(), listCategories: async () => [], listTasks: async () => [],
      limit: () => 3, now: Date.now, warn: vi.fn(),
    });
    const app = autoLoopRouter(repository, projects, status, async () => autoLoopEffectiveState({
      schedulerRunning: false, personalContractRefusal: "refused",
      budget: { kind: "verdict", verdict: { ok: false, reason: "stopped", tierKey: null, period: null } },
    }));
    const res = await app.request("/");
    expect(res.headers.get("cache-control")).toBe("no-store");
    const body = await res.json() as { projects: Array<{ enabled: boolean }>; effective: { running: boolean; reasons: Array<{ code: string }> } };
    expect(body.projects[0]?.enabled).toBe(true);
    expect(body.effective.running).toBe(false);
    expect(body.effective.reasons.map((reason) => reason.code)).toEqual(["separate_account_route_missing", "org_budget_stopped"]);
  } finally { db.close(); }
});
