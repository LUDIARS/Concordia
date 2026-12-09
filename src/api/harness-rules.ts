/**
 * /v1/harness-rules API。 子会社ガードが参照する共通ハーネスルールの CRUD。
 * loopback 信頼境界 (token 不要)。 spec/feature/subsidiary-delegation.md §2.2 / §5。
 *
 * builtin ルールは無効化 (enabled=0) は可能だが削除はできない。
 */

import { Hono } from "hono";
import { z } from "zod";
import type { HarnessRulesRepo, HarnessRuleRow } from "../db/harness-rules-repo.js";

const CreateSchema = z.object({
  kind: z.enum(["allow", "block"]),
  title: z.string().max(120).optional(),
  description: z.string().min(1).max(8000),
  enabled: z.boolean().optional(),
  sort_order: z.number().int().optional(),
  // チームスコープ (spec/feature/teams.md §3.2)。 省略 = グローバルルール。
  team_id: z.string().trim().min(1).max(200).nullable().optional(),
  // 部署スコープ (spec/feature/departments.md §6)。 1 行は 1 つのスコープにだけ属する。
  department_id: z.string().trim().min(1).max(200).nullable().optional(),
}).refine((rule) => !(rule.team_id && rule.department_id), {
  message: "team_id and department_id are mutually exclusive",
  path: ["department_id"],
});

const PatchSchema = z.object({
  kind: z.enum(["allow", "block"]).optional(),
  title: z.string().max(120).optional(),
  description: z.string().min(1).max(8000).optional(),
  enabled: z.boolean().optional(),
  sort_order: z.number().int().optional(),
});

export interface HarnessRulesApiDeps {
  repo: HarnessRulesRepo;
}

export function harnessRulesRouter(deps: HarnessRulesApiDeps): Hono {
  const app = new Hono();

  const serialize = (r: HarnessRuleRow) => ({ ...r, enabled: r.enabled === 1, builtin: r.builtin === 1 });

  app.get("/", async (c) => {
    const all = c.req.query("all") === "1";
    const teamId = (c.req.query("team_id") ?? "").trim();
    const departmentId = (c.req.query("department_id") ?? "").trim();
    // scope=all は全部署の行も含める (監査・棚卸し用)。 既定では部署行を出さない。
    const includeAllScopes = c.req.query("scope") === "all";
    return c.json({
      rules: (await deps.repo.list({
        includeDisabled: all,
        teamId: teamId || undefined,
        departmentId: departmentId || undefined,
        includeAllScopes,
      })).map(serialize),
    });
  });

  app.post("/", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = CreateSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    // ダッシュボード追加は常に非 builtin (builtin は seed 専用)。
    const row = await deps.repo.create({ ...parsed.data, builtin: false });
    return c.json({ rule: serialize(row) }, 201);
  });

  app.patch("/:id", async (c) => {
    const id = c.req.param("id");
    if (!await deps.repo.find(id)) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = PatchSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const row = await deps.repo.update(id, parsed.data);
    return c.json({ rule: row ? serialize(row) : null });
  });

  app.delete("/:id", async (c) => {
    const r = await deps.repo.remove(c.req.param("id"));
    if (!r.ok) {
      const status = r.reason === "not_found" ? 404 : 409;
      return c.json({ error: r.reason }, status);
    }
    return c.json({ ok: true });
  });

  return app;
}
