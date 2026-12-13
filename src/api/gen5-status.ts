/**
 * GET /v1/gen5/projects/:code/status — Gen5 の 8 ステップの状態・関係するサービス・Actio の終わっていないタスク。
 * loopback の信頼境界に乗る読み取り専用の口。 源の失敗は 200 のまま各 error に入れ、 未登録のコードだけ 404。
 *
 * @implements spec/feature/gen5-flow-status.md 契約 C1
 */
import { Hono } from "hono";
import type { Gen5StatusService } from "../gen5-flow/application/project-status.js";

export function gen5StatusRouter(service: Pick<Gen5StatusService, "projectStatus">): Hono {
  const app = new Hono();
  app.use("*", async (c, next) => { c.header("cache-control", "no-store"); await next(); });
  app.get("/projects/:code/status", async (c) => {
    const status = await service.projectStatus(c.req.param("code"));
    if (!status) return c.json({ error: "project_not_registered" }, 404);
    return c.json(status);
  });
  return app;
}
