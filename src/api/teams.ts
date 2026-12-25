import { randomUUID } from "node:crypto";
import { Hono } from "hono";
import { z } from "zod";
import { TeamRoleNames } from "../team-role-assignments/request.js";
import { RESERVED_TEAM_CHANNEL_NAMES } from "../team-channel-layout/surface-names.js";
import { normalizeExtraChannelNames } from "../team-channel-layout/extra-channel-names.js";
import type { TeamMetrics, TeamMetricsRepo } from "../db/team-metrics-repo.js";
import type { TeamRow, TeamsRepo } from "../db/teams-repo.js";
import type { SubsidiaryRepo } from "../db/subsidiary-repo.js";
import type { DepartmentsRepo } from "../db/departments-repo.js";
import { checkDepartmentOwnership } from "../departments/ownership.js";
import { eventBus } from "../events.js";
import type { AdminActorGuard } from "./admin-actor-guard.js";
import { TEAM_CARD_POST_KINDS } from "../shared/team-cards.js";
import { requiredTeamCardSurfaceMissing } from "../shared/team-card-routing.js";

const PrRulesSchema = z.object({
  base: z.string().trim().min(1).max(200)
    .refine(isSafeGitBranchName, "invalid git branch name"),
  push: z.literal("revisor"),
}).strict();

/** 撤廃済み (spec/feature/session-fragment.md)。 保存済みチーム設定の読み込みを壊さないよう受け付けるだけで使わない。 */
const RetiredVibesDefaultsSchema = z.object({
  claim_sec: z.number().int().positive().max(86_400),
}).strict();

const SettingsSchema = z.object({
  retire_empty_legacy_channels: z.boolean().optional(),
  discord_role_names: TeamRoleNames.optional(),
  discord_member_tags: z.record(z.string(), z.array(z.string().refine(tag => {
    const length = Array.from(tag).length;
    return length >= 1 && length <= 32;
  }, "expected a tag of 1–32 characters")).max(10)).optional(),
  extra_channels: z.unknown().transform((value, ctx) => {
    const names = normalizeExtraChannelNames(value, RESERVED_TEAM_CHANNEL_NAMES);
    if (names !== null) return names;
    ctx.addIssue({ code: "custom", message: "expected up to 20 distinct non-reserved channel names of 1–100 characters" });
    return z.NEVER;
  }).optional(),
  revisor_lane: z.enum(["local", "github"]).optional(),
  pr_rules: PrRulesSchema.optional(),
  test_policy: z.enum(["confirm-queue", "custos-unity"]).optional(),
  worktree: z.enum(["allowed", "repo-root-only"]).optional(),
  visibility: z.enum(["public", "private"]).optional(),
  vibes_defaults: RetiredVibesDefaultsSchema.optional(),
}).strict().refine(settings =>
  Object.keys(settings.discord_member_tags ?? {}).every(role => settings.discord_role_names?.includes(role)),
{ path: ["discord_member_tags"], message: "each tag key must be a registered Discord role name" });

const RepositoriesSchema = z.array(z.string().trim().min(1).max(500)).max(200)
  .refine((repos) => new Set(repos).size === repos.length, "duplicate repository");

const CreateSchema = z.object({
  name: z.string().trim().min(1).max(100),
  slug: z.string().min(1).max(100).regex(/^[a-z0-9]+(?:-[a-z0-9]+)*$/),
  subsidiary_id: z.string().trim().min(1).max(120).nullable().optional(),
  // 所属部署 (spec/feature/departments.md)。 チームと同じ会社の稼働中の部署だけ。
  department_id: z.string().trim().min(1).max(120).nullable().optional(),
  repos: RepositoriesSchema.default([]),
  settings: SettingsSchema.default({}),
  rules_text: z.string().max(50_000).default(""),
});

// 所有者の変更は既存 session / Discord surface の可視境界を変えるため禁止する。
const PatchSchema = CreateSchema.partial().omit({ subsidiary_id: true });

/**
 * チーム面へ載せる報告カード。 種別は面へのルーティング (team-card-routing.ts) に
 * 対応する固定集合に限る — 任意の面へ任意本文を投げられる口にはしない。
 */
const CardSchema = z.object({
  // 受付種別の正本は shared/team-cards.ts (spec/feature/director-workflow.md §3)。
  kind: z.enum(TEAM_CARD_POST_KINDS),
  title: z.string().trim().min(1).max(200),
  body: z.string().trim().min(1).max(20_000),
}).strict();

export type TeamSettings = z.infer<typeof SettingsSchema>;

/**
 * `pr_rules.base` is rendered into delegation instructions and may later be passed to Git.
 * Keep the accepted subset deliberately conservative so control characters, Markdown escapes,
 * and refname metacharacters cannot turn a typed setting into prompt or command syntax.
 */
function isSafeGitBranchName(value: string): boolean {
  if (!/^[A-Za-z0-9][A-Za-z0-9._/-]*$/.test(value)) return false;
  if (value === "@" || value.includes("..") || value.includes("//") || value.includes("@{")) return false;
  return value.split("/").every((segment) =>
    segment.length > 0 && !segment.startsWith(".") && !segment.endsWith(".") && !segment.endsWith(".lock"));
}

/** teams.settings_json を typed TeamSettings へ解決する。下流の消費経路の共通入口。 */
export function parseTeamSettings(row: TeamRow): TeamSettings {
  return SettingsSchema.parse(JSON.parse(row.settings_json) as unknown);
}

/**
 * @param authorizeWrite チームの作成と変更 (repos / settings / rules) の前に行為者を確かめる。
 *   AI セッションも loopback の口を呼べるので、 ここを素通しにしない (設計 v0.3 第 1 部 §6)。
 *   報告カード (POST /:id/cards) は朝礼などの委託が投稿する口なので掛けない。
 */
export function teamsRouter(
  repo: TeamsRepo,
  authorizeWrite: AdminActorGuard,
  metrics?: TeamMetricsRepo,
  subsidiaries?: SubsidiaryRepo,
  departments?: DepartmentsRepo,
): Hono {
  const app = new Hono();

  /** チームの所属部署を検証する。 null / 未指定は常に可。 エラーコードを返す。 */
  const departmentError = async (departmentId: string | null | undefined, organizationId: string | null): Promise<string | null> => {
    if (!departmentId) return null;
    if (!departments) return "department_registry_unavailable";
    const department = await departments.find(departmentId);
    if (!department) return "department_not_found";
    const ownership = checkDepartmentOwnership(department, organizationId);
    return ownership.ok ? null : ownership.denial;
  };

  app.get("/", async (c) => {
    const byTeam = await metrics?.collect() ?? null;
    // 無指定は従来の本社スコープ。子会社チームは明示 query でだけ返す。
    const requestedSubsidiaryId = c.req.query("subsidiary_id")?.trim();
    const rows = requestedSubsidiaryId
      ? await repo.listForSubsidiary(requestedSubsidiaryId)
      : await repo.listForSubsidiary(null);
    return c.json({
      teams: await Promise.all(rows.map(async (team) => ({
        ...(await serializeTeam(repo, team)),
        ...(byTeam ? { metrics: byTeam.get(team.id) ?? EMPTY_METRICS } : {}),
      }))),
    });
  });

  // チーム詳細タブのコストグラフ用時系列 (cost_usage_samples の read model)。
  app.get("/:id/cost", async (c) => {
    if (!metrics) return c.json({ error: "metrics_unavailable" }, 503);
    const team = await repo.find(c.req.param("id"));
    if (!team) return c.json({ error: "not_found" }, 404);
    const nowSec = Math.floor(Date.now() / 1000);
    const since = readPositiveInt(c.req.query("since")) ?? nowSec - 7 * 86_400;
    const bucket = readPositiveInt(c.req.query("bucket")) ?? 3600;
    return c.json({
      team_id: team.id,
      bucketSec: bucket,
      points: await metrics.costSeries(team.id, since, bucket),
    });
  });

  // loopback は本人の証明にならないので、 管理トークンで行為者を確かめてから受ける。
  app.post("/", authorizeWrite, async (c) => {
    const parsed = CreateSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_team", detail: parsed.error.flatten() }, 400);
    const subsidiaryId = parsed.data.subsidiary_id ?? null;
    if (subsidiaryId && (!subsidiaries || !await subsidiaries.find(subsidiaryId))) {
      return c.json({ error: "subsidiary_not_found" }, 404);
    }
    const createDepartmentError = await departmentError(parsed.data.department_id, subsidiaryId);
    if (createDepartmentError) return c.json({ error: createDepartmentError }, 400);
    const row = await repo.create(parsed.data);
    await repo.setRepos(row.id, parsed.data.repos);
    eventBus.emit({
      type: "team.created",
      event_id: randomUUID(),
      team_id: row.id,
      name: row.name,
      slug: row.slug,
      ts: Math.floor(Date.now() / 1000),
    });
    return c.json({ team: await serializeTeam(repo, row) }, 201);
  });

  app.patch("/:id", authorizeWrite, async (c) => {
    const parsed = PatchSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_team", detail: parsed.error.flatten() }, 400);
    const current = await repo.find(c.req.param("id"));
    if (!current) return c.json({ error: "not_found" }, 404);
    const patchDepartmentError = await departmentError(parsed.data.department_id, current.subsidiary_id);
    if (patchDepartmentError) return c.json({ error: patchDepartmentError }, 400);
    const row = await repo.patch(current.id, parsed.data);
    if (!row) return c.json({ error: "not_found" }, 404);
    if (parsed.data.repos) await repo.setRepos(row.id, parsed.data.repos);
    eventBus.emit({
      type: "team.changed",
      event_id: randomUUID(),
      team_id: row.id,
      fields: Object.keys(parsed.data),
      ts: Math.floor(Date.now() / 1000),
    });
    return c.json({ team: await serializeTeam(repo, row) });
  });

  /**
   * 一時停止 / 再開 (2026-08-27 neco 指示: 作業していないチームは一時的に止められる)。
   *
   * 一時停止中のチームは定時 fanout (朝礼 / 定例 / issue scout / タスク整理) の対象から
   * 外れる。 アーカイブではないので、 手動 spawn・チーム面・設定はそのまま生きる。
   * 冪等 — 既に同じ状態なら 200 でそのまま返す。
   */
  const setSuspended = async (idOrSlug: string, suspended: boolean): Promise<{ team: TeamRow } | null> => {
    const team = await repo.findByIdOrSlug(idOrSlug);
    if (!team) return null;
    const changed = (team.suspended_at !== null) !== suspended;
    const row = await repo.setSuspended(team.id, suspended);
    if (!row) return null;
    if (changed) {
      eventBus.emit({
        type: "team.changed",
        event_id: randomUUID(),
        team_id: row.id,
        fields: ["suspended_at"],
        ts: Math.floor(Date.now() / 1000),
      });
    }
    return { team: row };
  };
  app.post("/:id/suspend", async (c) => {
    const result = await setSuspended(c.req.param("id"), true);
    if (!result) return c.json({ error: "not_found" }, 404);
    return c.json({ team: await serializeTeam(repo, result.team) });
  });
  app.post("/:id/resume", async (c) => {
    const result = await setSuspended(c.req.param("id"), false);
    if (!result) return c.json({ error: "not_found" }, 404);
    return c.json({ team: await serializeTeam(repo, result.team) });
  });

  /**
   * 朝礼 / 定例 delegation からチーム面へ報告カードを投稿する。
   *
   * 投稿自体は Discord bot 側 (team-post-card.ts) が team.card_requested を受けて行う。
   * ここは「どのチームの、 どの種別のカードか」 を検証してイベントに載せるだけ。
   */
  app.post("/:id/cards", async (c) => {
    const team = await repo.findByIdOrSlug(c.req.param("id"));
    if (!team) return c.json({ error: "not_found" }, 404);
    const parsed = CardSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_card", detail: parsed.error.flatten() }, 400);
    // 権限限定カードは安全なフォールバック先が無いため、 management 面を受理前に検証する。
    if (await requiredTeamCardSurfaceMissing(repo, team.id, parsed.data.kind)) {
      return c.json({
        error: "team_surface_missing",
        team_id: team.id,
        kind: parsed.data.kind,
        detail: "この種別を出す面がこのチームに用意されていません。 チームの面を再プロビジョニングしてください。",
      }, 409);
    }
    eventBus.emit({
      type: "team.card_requested",
      team_id: team.id,
      kind: parsed.data.kind,
      title: parsed.data.title,
      body: parsed.data.body,
      ts: Math.floor(Date.now() / 1000),
    });
    // 既存 kind は面が未プロビジョニングなら bot 側でスキップする従来動作を保つ。
    return c.json({ accepted: true, team_id: team.id, kind: parsed.data.kind }, 202);
  });

  return app;
}

const EMPTY_METRICS: TeamMetrics = {
  goal_count: 0,
  active_case_count: 0,
  active_session_count: 0,
  today_cost_tokens: 0,
};

function readPositiveInt(value: string | undefined): number | null {
  const parsed = Number(value);
  return Number.isInteger(parsed) && parsed > 0 ? parsed : null;
}

async function serializeTeam(
  repo: TeamsRepo,
  row: TeamRow,
): Promise<TeamRow & { settings: TeamSettings; repos: string[]; suspended: boolean }> {
  return {
    ...row,
    settings: parseTeamSettings(row),
    repos: await repo.repos(row.id),
    suspended: row.suspended_at !== null,
  };
}
