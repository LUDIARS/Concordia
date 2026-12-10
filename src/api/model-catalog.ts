/**
 * /v1/model-catalog API — delegation テンプレ / spawn が選べるモデル候補の CRUD。
 *
 * Concordia は loopback (既定 127.0.0.1:11111) 限定で動くので bearer token は要求しない
 * (delegation CRUD と同じ信頼境界)。 spec/delegation.md §6。
 */

import { Hono } from "hono";
import { z } from "zod";
import type { ModelRoleRepo } from "../db/model-role-repo.js";
import { resolveRoleSnapshot } from "../model-catalog/role-policy.js";
import { buildRoleMap } from "../model-catalog/role-map.js";
import { randomUUID } from "node:crypto";
import {
  MODEL_PROVIDERS,
  type ModelCatalogRepo,
  type ModelProvider,
} from "../db/model-catalog-repo.js";

const ProviderEnum = z.enum(
  MODEL_PROVIDERS as unknown as [ModelProvider, ...ModelProvider[]],
);

const CreateSchema = z.object({
  model_id: z.string().min(1).max(120),
  label: z.string().max(120).optional(),
  provider: ProviderEnum.optional(),
  sort_order: z.number().int().optional(),
  is_active: z.boolean().optional(),
});

const PatchSchema = z.object({
  model_id: z.string().min(1).max(120).optional(),
  label: z.string().max(120).optional(),
  provider: ProviderEnum.optional(),
  sort_order: z.number().int().optional(),
  is_active: z.boolean().optional(),
});

export interface ModelCatalogApiDeps {
  repo: ModelCatalogRepo;
  roles?: ModelRoleRepo;
  now?: () => number;
  /** カタログ・役割が変わった後に呼ぶ (role map ファイルの書き直し)。 */
  onRoleMapChanged?: () => void;
}

export function modelCatalogRouter(deps: ModelCatalogApiDeps): Hono {
  const app = new Hono();
  const changed = () => {
    try { deps.onRoleMapChanged?.(); } catch { /* 書き出し失敗で API 応答は変えない */ }
  };
  // 役割 → モデル ID の対応表。 LUDIARS の各サービスはモデル ID を直書きせずこれを使う。
  app.get("/role-map", async (c) => c.json(buildRoleMap({ roles: await deps.roles?.list() ?? [],
    catalog: await deps.repo.list(), nowMs: (deps.now ?? Date.now)() })));
  app.get("/refresh-status",async (c) => c.json({status:await deps.roles?.refreshStatus() ?? null}));
  app.get("/roles/:provider/:role", async (c) => {
    if (!deps.roles) return c.json({ error:"model_catalog_unavailable" },503);
    const snapshot = await deps.roles.find(c.req.param("provider"),c.req.param("role"));
    if (!snapshot) return c.json({ error:"model_role_not_found" },404);
    try { return c.json(resolveRoleSnapshot(snapshot,(deps.now ?? Date.now)(),c.req.query("context"))); }
    catch (error) { return c.json({ error:error instanceof Error ? error.message : "model_snapshot_invalid" },503); }
  });
  app.patch("/roles/:provider/:role", async (c) => {
    const parsed = z.object({ pinned:z.boolean(),expectedRevision:z.string().min(1) }).strict().safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error:"invalid_body" },400);
    const current = await deps.roles?.find(c.req.param("provider"),c.req.param("role"));
    if (!current) return c.json({ error:"model_role_not_found" },404);
    const next = { ...current,pinned:parsed.data.pinned,revision:randomUUID() };
    if (!await deps.roles!.adopt(parsed.data.expectedRevision,next,"manual_pin_changed",(deps.now ?? Date.now)())) return c.json({ error:"revision_conflict" },409);
    changed();
    return c.json(next);
  });
  app.post("/roles/:provider/:role/rollback", async (c) => {
    const parsed = z.object({ revision:z.string().min(1) }).strict().safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error:"invalid_body" },400);
    if (!await deps.roles?.rollback(c.req.param("provider"),c.req.param("role"),parsed.data.revision,randomUUID(),(deps.now ?? Date.now)())) return c.json({ error:"rollback_unavailable" },409);
    changed();
    return c.json(await deps.roles!.find(c.req.param("provider"),c.req.param("role")));
  });

  function serialize(row: Awaited<ReturnType<ModelCatalogRepo["find"]>>) {
    if (!row) return row;
    return { ...row, is_active: row.is_active === 1 };
  }

  // GET: 既定は active のみ。 ?all=1 で inactive 含む (管理 UI 用)。
  app.get("/", async (c) => {
    const includeInactive = c.req.query("all") === "1";
    const rows = await deps.repo.list({ includeInactive });
    return c.json({ models: rows.map(serialize) });
  });

  app.post("/", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = CreateSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    try {
      const row = await deps.repo.create(parsed.data);
      changed();
      return c.json({ model: serialize(row) }, 201);
    } catch (err) {
      // UNIQUE(provider, model_id) 違反など
      return c.json({ error: "create_failed", detail: (err as Error).message }, 409);
    }
  });

  app.patch("/:id", async (c) => {
    const id = c.req.param("id");
    if (!await deps.repo.find(id)) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = PatchSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    try {
      const row = await deps.repo.update(id, parsed.data);
      changed();
      return c.json({ model: serialize(row) });
    } catch (err) {
      return c.json({ error: "update_failed", detail: (err as Error).message }, 409);
    }
  });

  app.delete("/:id", async (c) => {
    const id = c.req.param("id");
    const ok = await deps.repo.remove(id);
    if (!ok) return c.json({ error: "not_found" }, 404);
    changed();
    return c.json({ ok: true });
  });

  return app;
}
