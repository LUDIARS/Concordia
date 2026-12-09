import { Hono } from "hono";
import type { TriageRuntime } from "../taskflow/triage-runtime.js";

export function taskflowTriageRouter(triage: Pick<TriageRuntime, "read" | "run">): Hono {
  const app = new Hono();
  app.get("/", async (c) => {
    c.header("Cache-Control", "no-store");
    const date = c.req.query("date");
    if (date && !/^\d{4}-\d{2}-\d{2}$/.test(date)) return c.json({ error: "日付は YYYY-MM-DD で指定してください。" }, 400);
    const report = await triage.read(date);
    return report ? c.json(report) : c.json({ error: "棚卸しの記録がありません。" }, 404);
  });
  app.post("/run", async (c) => {
    const date = await triage.run();
    return date ? c.json({ date, report: `/v1/admin/taskflow-triage?date=${date}` }, 202)
      : c.json({ error: "この拠点では棚卸しを実行できません。" }, 409);
  });
  return app;
}
