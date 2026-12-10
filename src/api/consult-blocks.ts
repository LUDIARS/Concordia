/**
 * 相談 API を止めた依頼者の管理 API (`/v1/admin/consult-blocks`)。 読み書きとも管理トークンを要求する。
 *
 * - GET    /            止めた依頼者の一覧。 依頼者は HMAC で持つので ID は出さない (理由の種類・理由・止めた時刻・鍵の版)。
 * - POST   /            { platform, requester_id, reason?, reason_kind? } を止める。 動いている相談も次の発言から定型文だけを返す。
 *                      reason_kind は `policy_violation` (規約違反。 人ごとの削除の後も期限まで残す) か `other` (既定)。
 *                      HMAC の鍵が読み込まれていなければ 503。
 * - DELETE /:platform/:requester_id   止めるのをやめる。
 * - DELETE /marks/:id  印を行 ID で消す (照合できない鍵の版の印を、 持ち主が確かめて消すため)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §10.3・D12
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §4
 */
import { Hono, type MiddlewareHandler } from "hono";
import type { ConsultIntakePlatform } from "../db/consult-intake-repo.js";
import {
  CONSULT_BLOCK_REASON_KINDS,
  ConsultRequesterBlocksUnavailableError,
  type ConsultBlockReasonKind,
  type ConsultRequesterBlocksRepo,
} from "../db/consult-requester-blocks-repo.js";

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
  app.get("/", async (c) => {
    const blocks = repo();
    if (!blocks) return c.json({ error: "consult_blocks_unavailable" }, 503);
    return c.json({ blocks: await blocks.list() });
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
    const reasonKind = body.reason_kind === undefined ? "other" : body.reason_kind;
    if (!(CONSULT_BLOCK_REASON_KINDS as readonly unknown[]).includes(reasonKind)) {
      return c.json({ error: "reason_kind must be policy_violation or other" }, 400);
    }
    try {
      await blocks.add({ platform, requesterId, reason, reasonKind: reasonKind as ConsultBlockReasonKind, nowSec: (deps.nowSec ?? (() => Math.floor(Date.now() / 1000)))() });
    } catch (error) {
      if (error instanceof ConsultRequesterBlocksUnavailableError) return c.json({ error: "consult_blocks_keys_unavailable" }, 503);
      return c.json({ error: "invalid requester_id for the platform" }, 400);
    }
    return c.json({ ok: true });
  });
  app.delete("/marks/:id", async (c) => {
    const blocks = repo();
    if (!blocks) return c.json({ error: "consult_blocks_unavailable" }, 503);
    const id = Number(c.req.param("id"));
    if (!Number.isInteger(id) || id <= 0) return c.json({ error: "invalid mark id" }, 400);
    return c.json({ ok: true, removed: await blocks.removeMark(id) });
  });
  app.delete("/:platform/:requesterId", async (c) => {
    const blocks = repo();
    if (!blocks) return c.json({ error: "consult_blocks_unavailable" }, 503);
    const platform = platformOf(c.req.param("platform"));
    const requesterId = c.req.param("requesterId");
    if (!platform || !ID.test(requesterId)) return c.json({ error: "invalid platform or requester_id" }, 400);
    return c.json({ ok: true, removed: await blocks.remove(platform, requesterId) });
  });
  return app;
}
