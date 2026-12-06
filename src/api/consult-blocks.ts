/**
 * 相談 API を止めた依頼者の管理 API (`/v1/admin/consult-blocks`)。 読み書きとも管理トークンを要求する。
 *
 * - GET    /            止めた依頼者の一覧 (env で止めた分は含めない。 env は Cc の設定で見る)。
 * - POST   /            { platform, requester_id, reason? } を止める。 動いている相談も次の発言から定型文だけを返す。
 * - DELETE /:platform/:requester_id   止めるのをやめる。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §4
 */
import { Hono, type MiddlewareHandler } from "hono";
import type { ConsultIntakePlatform, ConsultRequesterBlocksRepo } from "../db/consult-intake-repo.js";

const ID = /^[A-Za-z0-9_-]{1,64}$/;

function platformOf(value: unknown): ConsultIntakePlatform | null {
  return value === "discord" || value === "slack" ? value : null;
}

export function consultBlocksRouter(deps: {
  blocks: () => ConsultRequesterBlocksRepo | null;
  authorize: MiddlewareHandler;
  nowSec?: () => number;
}): Hono {
  const app = new Hono();
  app.use("*", deps.authorize);
  const repo = () => deps.blocks();
  app.get("/", (c) => {
    const blocks = repo();
    if (!blocks) return c.json({ error: "consult_blocks_unavailable" }, 503);
    return c.json({ blocks: blocks.list() });
  });
  app.post("/", async (c) => {
    const blocks = repo();
    if (!blocks) return c.json({ error: "consult_blocks_unavailable" }, 503);
    let body: Record<string, unknown>;
    try {
      body = await c.req.json<Record<string, unknown>>();
    } catch {
      return c.json({ error: "invalid JSON" }, 400);
    }
    const platform = platformOf(body.platform);
    const requesterId = typeof body.requester_id === "string" ? body.requester_id.trim() : "";
    if (!platform || !ID.test(requesterId)) return c.json({ error: "platform (discord|slack) and requester_id are required" }, 400);
    const reason = typeof body.reason === "string" ? body.reason.trim().slice(0, 200) : "";
    blocks.add({ platform, requesterId, reason, nowSec: (deps.nowSec ?? (() => Math.floor(Date.now() / 1000)))() });
    return c.json({ ok: true });
  });
  app.delete("/:platform/:requesterId", (c) => {
    const blocks = repo();
    if (!blocks) return c.json({ error: "consult_blocks_unavailable" }, 503);
    const platform = platformOf(c.req.param("platform"));
    const requesterId = c.req.param("requesterId");
    if (!platform || !ID.test(requesterId)) return c.json({ error: "invalid platform or requester_id" }, 400);
    return c.json({ ok: true, removed: blocks.remove(platform, requesterId) });
  });
  return app;
}
