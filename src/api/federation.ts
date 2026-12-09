/**
 * /v1/federation — マルチ拠点連合の管理 API (本社側、loopback 信頼境界)。
 *
 * この API は既存の /v1 面 (loopback 専用) にだけ生える。拠点からの inbound は
 * 連合 listener (src/federation/hq-listener.ts、別ポート) が受け、こちらへは来ない。
 *
 *   GET  /v1/federation                → 一覧 (登録 + ライブ接続状態 + 未配送数)
 *   POST /v1/federation/sites          → 拠点登録 + トークン発行 (平文はこの応答のみ)
 *   POST /v1/federation/sites/:id/revoke → 失効 (+ 接続中なら切断)
 *   PUT  /v1/federation/sites/:id/departments → 担当 guild の設定
 *   PUT  /v1/federation/sites/:id/villa-pc → Villa PC との対応設定
 *   GET/PUT /v1/federation/sites/:id/projects → 担当プロジェクト (`/spawn` の自動振り分け)
 *   POST /v1/federation/sites/:id/config → 現在の設定を明示再配布
 */

import { Hono } from "hono";
import { z } from "zod";
import type { FederationSitesRepo } from "../db/federation-sites-repo.js";
import type { FederationOutboxRepo } from "../db/federation-outbox-repo.js";
import type { FederationConnections } from "../federation/hq-connections.js";
import { INQUIRY_HQ, INQUIRY_MAX_PROMPT, INQUIRY_MAX_TIMEOUT_SEC, INQUIRY_MIN_TIMEOUT_SEC, SITE_ID_PATTERN } from "../federation/protocol.js";
import type {
  FederationListenerConfig,
  FederationListenerPatch,
  FederationSiteConfig,
  FederationSitePatch,
} from "../federation/listener-settings.js";
import { reportError } from "../errors.js";
import type { SiteProjectsStore } from "../federation/site-projects.js";
import { pendingReasons, type TaskLedger } from "../federation/task-ledger.js";
import { TASK_DATA_CLASSES, TASK_STAGES } from "../federation/task-assignment-policy.js";

const CreateSiteSchema = z.object({
  site_id: z.string().regex(SITE_ID_PATTERN, "site_id must match [a-z0-9][a-z0-9-]{1,63}"),
  name: z.string().max(200).nullable().optional(),
});
const DepartmentsSchema = z.object({
  departments: z.array(z.string().min(1).max(100)).max(100),
});
const InquirySchema = z.object({
  target: z.union([z.literal(INQUIRY_HQ), z.string().regex(SITE_ID_PATTERN)]),
  prompt: z.string().trim().min(1).max(INQUIRY_MAX_PROMPT),
  project: z.string().regex(/^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$/).optional(),
  timeout_sec: z.number().int().min(INQUIRY_MIN_TIMEOUT_SEC).max(INQUIRY_MAX_TIMEOUT_SEC).optional(),
}).strict();
const SubmitTaskSchema = z.object({
  project: z.string().trim().min(1).max(100),
  provider: z.string().trim().min(1).max(100),
  data_class: z.enum(TASK_DATA_CLASSES),
  untrusted_input: z.boolean(),
  brief: z.string().trim().min(1).max(8_000),
  stage: z.enum(TASK_STAGES).optional(),
}).strict();
const VillaPcSchema = z.object({ villa_pc_id: z.string().min(1).max(200).nullable() });
const ProjectsSchema = z.object({ projects: z.array(z.string().trim().min(1).max(100)).max(200) }).strict();
const SiteRoleSchema = z.object({
  hq_url: z.string().trim().min(1).max(500).nullable().optional(),
  site_id: z.string().regex(SITE_ID_PATTERN).nullable().optional(),
  token: z.string().trim().min(1).max(500).nullable().optional(),
}).strict();
const ListenerSchema = z.object({
  enabled: z.boolean().optional(),
  port: z.number().int().min(1).max(65535).nullable().optional(),
  host: z.string().trim().min(1).max(200).nullable().optional(),
}).strict();

export interface FederationApiDeps {
  /** 管制のタスク台帳 (SPEC-FED-TASK-ASSIGN)。 未注入なら /tasks は 503。 */
  tasks?: Pick<TaskLedger, "submit" | "get" | "list" | "runners">;
  sites: FederationSitesRepo;
  /** 拠点ごとの担当プロジェクト (`/spawn` の自動振り分け)。 未注入なら設定 API は 503。 */
  siteProjects?: Pick<SiteProjectsStore, "get" | "set">;
  outbox: FederationOutboxRepo;
  connections: FederationConnections;
  /** listener が有効か。動的 status 未供給時の後方互換表示用。 */
  listenerEnabled: boolean;
  /** 接続中拠点の強制切断 (listener 起動時のみ供給)。 */
  disconnectSite?: (siteId: string, code: "revoked") => void;
  redistributeConfig?: (siteId: string) => boolean;
  /** listener の設定と実待ち受け状態。 */
  listenerStatus?: () => { config: FederationListenerConfig; running: { host: string; port: number } | null };
  /** listener 設定の更新 (即時に張り替える)。 */
  updateListener?: (patch: FederationListenerPatch) => Promise<
    | { ok: true; config: FederationListenerConfig; running: { host: string; port: number } | null }
    | { ok: false; error: string }
  >;
  /** 拠点ロールの設定と実接続状態 (token は含まない)。 */
  siteStatus?: () => {
    config: FederationSiteConfig;
    running: { hqUrl: string; siteId: string } | null;
  };
  /** 拠点ロール設定の更新 (即時に張り替える)。 */
  updateSite?: (patch: FederationSitePatch) => Promise<
    | { ok: true; config: FederationSiteConfig; running: { hqUrl: string; siteId: string } | null }
    | { ok: false; error: string }
  >;
  /** 拠点間ワンショット調査 (SPEC-FED-INQUIRY)。 未注入なら 503。 */
  requestInquiry?: (input: { target: string; prompt: string; project?: string; timeoutSec?: number }) => Promise<{
    ok: boolean;
    output: string;
    error: string | null;
    executedBy: string;
    durationMs: number | null;
  }>;
}

export function federationRouter(deps: FederationApiDeps): Hono {
  const app = new Hono();

  // listener の有効化は Concordia の設定で完結させる (env は代替手段)。
  // 設定変更は即時に張り替わるので、拠点を受け始めるのに再起動は要らない。
  app.get("/listener", (c) => {
    if (!deps.listenerStatus) return c.json({ error: "listener control is unavailable" }, 503);
    const status = deps.listenerStatus();
    return c.json({ ...status.config, running: status.running });
  });

  app.put("/listener", async (c) => {
    if (!deps.updateListener) return c.json({ error: "listener control is unavailable" }, 503);
    const parsed = ListenerSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    const result = await deps.updateListener(parsed.data);
    if (!result.ok) return c.json({ error: result.error }, 400);
    return c.json({ ...result.config, running: result.running });
  });

  // 拠点ロール (本社へ繋ぎに行く側) も Concordia の設定で完結させる。
  // token は書き込み専用 — 応答には設定済みかどうかしか出さない。
  app.get("/site", (c) => {
    if (!deps.siteStatus) return c.json({ error: "site control is unavailable" }, 503);
    const status = deps.siteStatus();
    return c.json({ ...status.config, running: status.running });
  });

  app.put("/site", async (c) => {
    if (!deps.updateSite) return c.json({ error: "site control is unavailable" }, 503);
    const parsed = SiteRoleSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    const result = await deps.updateSite(parsed.data);
    if (!result.ok) return c.json({ error: result.error }, 400);
    return c.json({ ...result.config, running: result.running });
  });

  app.get("/", (c) => {
    const sites = deps.sites.list().map((row) => {
      const live = deps.connections.get(row.site_id);
      return {
        site_id: row.site_id,
        name: row.name,
        status: row.status,
        connection: live ? "online" : "offline",
        connected_at: live?.connectedAtSec ?? null,
        last_seen_at: live?.lastSeenSec ?? row.last_seen_at,
        last_connected_at: row.last_connected_at,
        site_version: live?.siteVersion ?? row.site_version,
        departments: row.departments,
        villa_pc_id: row.villa_pc_id,
        pending_events: deps.outbox.pendingCount(row.site_id),
        created_at: row.created_at,
        revoked_at: row.revoked_at,
      };
    });
    return c.json({
      listener_enabled: deps.listenerStatus?.().config.enabled ?? deps.listenerEnabled,
      sites,
    });
  });

  app.post("/sites", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = CreateSiteSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    if (deps.sites.find(parsed.data.site_id)) {
      return c.json({ error: "site_exists", site_id: parsed.data.site_id }, 409);
    }
    const { row, token } = deps.sites.create({
      siteId: parsed.data.site_id,
      name: parsed.data.name ?? null,
    });
    // token 平文はこの応答のみ。保存は暗号化済み (federation-sites-repo)。
    return c.json({ ok: true, site_id: row.site_id, token }, 201);
  });

  app.post("/sites/:id/revoke", (c) => {
    const siteId = c.req.param("id");
    const revoked = deps.sites.revoke(siteId);
    if (!revoked) return c.json({ error: "site_not_found_or_already_revoked", site_id: siteId }, 404);
    deps.disconnectSite?.(siteId, "revoked");
    return c.json({ ok: true, site_id: siteId });
  });

  app.put("/sites/:id/departments", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = DepartmentsSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const siteId = c.req.param("id");
    if (!deps.sites.setDepartments(siteId, parsed.data.departments)) {
      return c.json({ error: "site_not_found", site_id: siteId }, 404);
    }
    // session_events は session 専用、Harness audit は tool 実行専用なので使わない。
    // errors 面は運用者へ即時に届き、割当変更の監査対象 (guild / site) を残せる。
    reportError("federation", "連合拠点の担当部署を更新しました", {
      site_id: siteId,
      departments: [...new Set(parsed.data.departments)],
    });
    return c.json({ ok: true, site_id: siteId, departments: [...new Set(parsed.data.departments)] });
  });

  app.put("/sites/:id/villa-pc", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = VillaPcSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const siteId = c.req.param("id");
    if (!deps.sites.setVillaPcId(siteId, parsed.data.villa_pc_id)) {
      return c.json({ error: "site_not_found", site_id: siteId }, 404);
    }
    reportError("federation", "連合拠点の Villa PC 対応を更新しました", {
      site_id: siteId,
      villa_pc_id: parsed.data.villa_pc_id,
    });
    return c.json({ ok: true, site_id: siteId, villa_pc_id: parsed.data.villa_pc_id });
  });

  // 拠点間ワンショット調査。 宛先 ("hq" か site_id) で 1 回だけ読み取り専用の claude -p を動かし、結果を待って返す。
  app.post("/inquiries", async (c) => {
    if (!deps.requestInquiry) return c.json({ error: "inquiry_unavailable" }, 503);
    const parsed = InquirySchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const outcome = await deps.requestInquiry({
      target: parsed.data.target,
      prompt: parsed.data.prompt,
      ...(parsed.data.project ? { project: parsed.data.project } : {}),
      ...(parsed.data.timeout_sec ? { timeoutSec: parsed.data.timeout_sec } : {}),
    });
    return c.json({
      ok: outcome.ok,
      executed_by: outcome.executedBy,
      output: outcome.output,
      error: outcome.error,
      duration_ms: outcome.durationMs,
    }, outcome.ok ? 200 : 502);
  });

  // 管制のタスク台帳 (SPEC-FED-TASK-ASSIGN)。 管制は LLM を動かさず、 接続中のランナーへ組織キーのタスクを貸し出す。
  // 本文 (brief) は登録の応答にも一覧にも出さない (台帳の外へ写しを増やさない)。
  app.post("/tasks", async (c) => {
    if (!deps.tasks) return c.json({ error: "task ledger is unavailable" }, 503);
    const parsed = SubmitTaskSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const task = deps.tasks.submit({
      project: parsed.data.project,
      provider: parsed.data.provider,
      dataClass: parsed.data.data_class,
      untrustedInput: parsed.data.untrusted_input,
      brief: parsed.data.brief,
      ...(parsed.data.stage ? { stage: parsed.data.stage } : {}),
    });
    return c.json({ ok: true, task }, 201);
  });

  app.get("/tasks", (c) => {
    if (!deps.tasks) return c.json({ error: "task ledger is unavailable" }, 503);
    return c.json({ tasks: deps.tasks.list(), runners: deps.tasks.runners() });
  });

  app.get("/tasks/:id", (c) => {
    if (!deps.tasks) return c.json({ error: "task ledger is unavailable" }, 503);
    const task = deps.tasks.get(c.req.param("id"));
    if (!task) return c.json({ error: "task_not_found" }, 404);
    // 待ち行列にある理由 (ランナーごとに、 配布の判断と同じ規則で)。
    return c.json({ task, runners: task.state === "queued" ? pendingReasons(deps.tasks, task) : [] });
  });

  app.get("/sites/:id/projects", (c) => {
    const siteId = c.req.param("id");
    if (!deps.sites.find(siteId)) return c.json({ error: "site_not_found", site_id: siteId }, 404);
    if (!deps.siteProjects) return c.json({ error: "site_projects_unavailable" }, 503);
    return c.json({ site_id: siteId, projects: deps.siteProjects.get(siteId) });
  });

  app.put("/sites/:id/projects", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = ProjectsSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const siteId = c.req.param("id");
    if (!deps.sites.find(siteId)) return c.json({ error: "site_not_found", site_id: siteId }, 404);
    if (!deps.siteProjects) return c.json({ error: "site_projects_unavailable" }, 503);
    const projects = deps.siteProjects.set(siteId, parsed.data.projects);
    reportError("federation", "連合拠点の担当プロジェクトを更新しました", { site_id: siteId, projects });
    return c.json({ ok: true, site_id: siteId, projects });
  });

  app.post("/sites/:id/config", (c) => {
    const siteId = c.req.param("id");
    const site = deps.sites.find(siteId);
    if (!site || site.status !== "active") return c.json({ error: "site_not_found_or_revoked", site_id: siteId }, 404);
    return c.json({ ok: true, site_id: siteId, delivered: deps.redistributeConfig?.(siteId) ?? false });
  });

  return app;
}
