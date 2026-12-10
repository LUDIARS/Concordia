import { Hono, type Context } from "hono";
import { bodyLimit } from "hono/body-limit";
import { parseAutoLoopToggle } from "../auto-loop/human-gate.js";
import type { AutoLoopRepository } from "../auto-loop/repository.js";
import type { AutoLoopStatus } from "../auto-loop/status.js";
import { categoryLabel } from "../auto-loop/scope-policy.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { AutoLoopEffectiveState } from "../auto-loop/effective-state.js";

/**
 * オートループの設定と状況 (`/v1/admin/auto-loop`)。
 *
 * - 読み出しは保存値 (ON/OFF) と並べて、 実効値 (`effective`: いま巡回しているか) と止まっている理由を返す
 *   (spec/feature/org-key-budget.md §12 の D9)。 保存値が ON でも、 巡回していなければ画面は OFF と理由を出す。
 * - 書き込みの管理トークンは、 このルートより前に置く auto-loop-write-guard.ts が求める。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §2・§12 (D9)
 */
export function autoLoopRouter(repository: AutoLoopRepository, projects: Pick<ProjectCodesRepo, "findByCode">,
  status: AutoLoopStatus, effective: () => Promise<AutoLoopEffectiveState>): Hono {
  const app = new Hono();
  app.use("*", bodyLimit({ maxSize: 1024 }));
  app.get("/", async (c) => {
    c.header("Cache-Control", "no-store");
    return c.json({ ...(await status.read()), effective: await effective() });
  });
  async function toggle(c: Context): Promise<{ enabled: boolean; label?: unknown } | Response> {
    if (c.req.header("sec-fetch-site") === "cross-site") return c.json({ error: "cross-site request" }, 403);
    if (!c.req.header("content-type")?.split(";")[0]?.trim().toLowerCase().endsWith("/json")) {
      return c.json({ error: "application/json required" }, 415);
    }
    const body: unknown = await c.req.json().catch(() => null);
    const enabled = parseAutoLoopToggle(body);
    if (enabled === null) return c.json({ error: "enabled must be a boolean" }, 400);
    return { enabled, label: typeof body === "object" && body && "label" in body ? body.label : undefined };
  }
  app.put("/mode/stampede", async (c) => {
    const value = await toggle(c);
    if (value instanceof Response) return value;
    await repository.setStampede(value.enabled);
    return c.json({ stampede: value.enabled });
  });
  app.put("/:code", async (c) => {
    const value = await toggle(c);
    if (value instanceof Response) return value;
    const { enabled } = value;
    const project = projects.findByCode(c.req.param("code"));
    if (!project) return c.json({ error: "project not found" }, 404);
    await repository.setEnabled(project.code, enabled);
    return c.json({ code: project.code, enabled });
  });
  app.put("/categories/toggle", async (c) => {
    const value = await toggle(c);
    if (value instanceof Response) return value;
    const { enabled } = value;
    const label = typeof value.label === "string" ? categoryLabel(value.label) : null;
    if (!label) return c.json({ error: "category not found" }, 404);
    const known = await status.hasCategory(label);
    if (known === false) return c.json({ error: "category not found" }, 404);
    if (known === undefined) return c.json({ error: "category list unavailable" }, 503);
    await repository.setCategoryEnabled(label, enabled);
    return c.json({ label, enabled });
  });
  return app;
}
