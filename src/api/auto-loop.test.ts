import Database from "better-sqlite3";
import { expect, it } from "vitest";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { ProjectCodesRepo } from "../db/project-codes-repo.js";
import { applyMigrations } from "../db/schema.js";
import { autoLoopRouter } from "./auto-loop.js";

it("persists explicit project toggle values and rejects unknown codes or invalid types", async () => {
  const db = new Database(":memory:");
  try {
    applyMigrations(db);
    const projects = new ProjectCodesRepo(db);
    projects.register({ code: "Cc", project: "Concordia", repoPath: "/cc", repoOrigin: null, addedBy: "test" });
    const makeApp = () => autoLoopRouter(new AutoLoopRepository(db), projects);
    const put = (code: string, enabled: unknown) => makeApp().request(`/${code}`, {
      method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify({ enabled }),
    });
    expect((await put("Other", true)).status).toBe(404);
    expect((await put("Cc", "true")).status).toBe(400);
    expect((await put("Cc", true)).status).toBe(200);
    expect(await (await makeApp().request("/")).json()).toEqual({ projects: [{ code: "Cc", project: "Concordia", enabled: true }] });
    expect((await put("Cc", false)).status).toBe(200);
    expect(await (await makeApp().request("/")).json()).toEqual({ projects: [{ code: "Cc", project: "Concordia", enabled: false }] });
  } finally { db.close(); }
});
