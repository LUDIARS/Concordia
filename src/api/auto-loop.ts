import { Hono } from "hono";
import { bodyLimit } from "hono/body-limit";
import { parseAutoLoopToggle } from "../auto-loop/human-gate.js";
import type { AutoLoopRepository } from "../auto-loop/repository.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";

export function autoLoopRouter(repository: AutoLoopRepository, projects: Pick<ProjectCodesRepo, "list" | "findByCode">): Hono {
  const app = new Hono();
  app.use("*", bodyLimit({ maxSize: 1024 }));
  app.get("/", (c) => {
    c.header("Cache-Control", "no-store");
    const enabled = repository.enabled();
    return c.json({ projects: projects.list().map(({ code, project }) => ({ code, project, enabled: enabled.has(code) })) });
  });
  app.put("/:code", async (c) => {
    if (c.req.header("sec-fetch-site") === "cross-site") return c.json({ error: "cross-site request" }, 403);
    if (!c.req.header("content-type")?.split(";")[0]?.trim().toLowerCase().endsWith("/json")) {
      return c.json({ error: "application/json required" }, 415);
    }
    const project = projects.findByCode(c.req.param("code"));
    if (!project) return c.json({ error: "project not found" }, 404);
    const enabled = parseAutoLoopToggle(await c.req.json().catch(() => null));
    if (enabled === null) return c.json({ error: "enabled must be a boolean" }, 400);
    repository.setEnabled(project.code, enabled);
    return c.json({ code: project.code, enabled });
  });
  return app;
}
