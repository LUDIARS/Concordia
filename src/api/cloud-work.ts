import { Hono } from "hono";
import { bodyLimit } from "hono/body-limit";
import { z } from "zod";
import type { SessionsRepo } from "../db/sessions-repo.js";
import { readSubsidiaryId } from "../shared/subsidiary-id.js";
import { mainRepositoryKey } from "../taskflow/repository-identity.js";
import type { CloudScope, CloudWorkRuntime } from "../cloud-work/runtime-service.js";
import { CloudWorkPlanSchema } from "../cloud-work/runtime-config.js";
import { CloudBatchDefinitionSchema } from "../cloud-work/batch-plan.js";
import type { CloudBatchKicker } from "../cloud-work/batch-kicker.js";
import { publicCloudError } from "../cloud-work/public-error.js";
import { cloudColabRoutes } from "./cloud-colab-routes.js";
import type { ColabService } from "../cloud-work/colab-service.js";
import { cloudAwsRoutes } from "./cloud-aws-routes.js";
import type { AwsService } from "../cloud-work/aws-service.js";
import {
  SESSION_SECRET_HEADER,
  SESSION_SECRET_INVALID_ERROR,
  verifySessionSecret,
} from "../personal-contract/session-secret.js";

const BatchCreate = CloudBatchDefinitionSchema.extend({ session_id: z.string().min(1).max(200) }).strict();
const SessionOnly = z.object({ session_id: z.string().min(1).max(200) }).strict();
const BatchListQuery = z.object({
  session_id: z.string().min(1).max(200),
  limit: z.coerce.number().int().min(1).max(50).default(20),
}).strict();
const BatchId = z.string().regex(/^[A-Za-z0-9_-]{1,90}$/);

const Id = z.string().regex(/^[A-Za-z0-9_-]{1,100}$/);
const Submit = z.object({ session_id: z.string().min(1).max(200), attemptId: Id, targetId: Id,
  taskReference: z.string().regex(/^actio:[A-Za-z0-9-]+$/), instruction: z.string().trim().min(1).max(12_000),
  computeReason: z.string().trim().min(1).max(1000), llmReason: z.string().trim().min(1).max(1000), gpuRequired: z.boolean(),
  work: CloudWorkPlanSchema.optional(),
}).strict();

/** Shares existing delegation's loopback/admin trust boundary, with task/repo/company scope. */
export function cloudWorkRouter(deps: {
  sessions: Pick<SessionsRepo, "findSession">;
  runtime: CloudWorkRuntime;
  batches?: CloudBatchKicker;
  colab?: ColabService;
  aws?: AwsService;
  authorizeSubmit?: (sessionId: string, scope: CloudScope) => Promise<void>;
  repositoryKey?: (path: string) => Promise<string>;
  /** セッション秘密の強制検証フラグ (設定レジストリ session.enforce_session_secret、既定 false)。 */
  enforceSessionSecret?: () => boolean;
}): Hono {
  const app = new Hono();
  const smallBody = bodyLimit({ maxSize: 32_000 }), batchBody = bodyLimit({ maxSize: 256_000 });
  const awsBody = bodyLimit({ maxSize: 64_000 });
  app.use("*", (c, next) => {
    const path = c.req.path;
    const limit = path.includes("/aws/") ? awsBody : path.endsWith("/batches") ? batchBody : smallBody;
    return limit(c, next);
  });
  app.use("*", async (c, next) => { c.header("Cache-Control", "no-store"); await next(); });
  app.onError((error, c) => {
    // Only our closed error vocabulary may leave the boundary; SDK/HTTP errors can contain tokens.
    return c.json({ error: publicCloudError(error) }, 409);
  });
  async function scope(id: string | undefined): Promise<CloudScope | null> {
    if (!id) return null;
    const session = await deps.sessions.findSession(id);
    if (!session || !["active", "blocked"].includes(session.status) || !session.repo_path) return null;
    return { repositoryKey: await (deps.repositoryKey ?? mainRepositoryKey)(session.repo_path), subsidiaryId: readSubsidiaryId(session.metadata) };
  }
  async function scopeWithSessionSecret(
    id: string | undefined,
    presentedSecret: string | undefined,
  ): Promise<{ ok: true; scope: CloudScope } | { ok: false; error: "cloud_active_session_required" | typeof SESSION_SECRET_INVALID_ERROR }> {
    if (!id) return { ok: false, error: "cloud_active_session_required" };
    const session = await deps.sessions.findSession(id);
    if (!session || !["active", "blocked"].includes(session.status) || !session.repo_path) {
      return { ok: false, error: "cloud_active_session_required" };
    }
    if (deps.enforceSessionSecret?.() && !verifySessionSecret(presentedSecret, session.metadata)) {
      return { ok: false, error: SESSION_SECRET_INVALID_ERROR };
    }
    return {
      ok: true,
      scope: {
        repositoryKey: await (deps.repositoryKey ?? mainRepositoryKey)(session.repo_path),
        subsidiaryId: readSubsidiaryId(session.metadata),
      },
    };
  }
  if (deps.colab) app.route("/colab", cloudColabRoutes({ colab: deps.colab, scope, authorizeSubmit: deps.authorizeSubmit }));
  if (deps.aws) app.route("/aws", cloudAwsRoutes({ aws: deps.aws, scope, authorizeSubmit: deps.authorizeSubmit }));
  app.get("/targets", async c => {
    const owner = await scope(c.req.query("session_id"));
    if (!owner) return c.json({ error: "cloud_active_session_required" }, 403);
    return c.json({ targets: await deps.runtime.availability(owner) });
  });
  app.post("/runs", async c => {
    const parsed = Submit.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_cloud_request" }, 400);
    const authorized = await scopeWithSessionSecret(parsed.data.session_id, c.req.header(SESSION_SECRET_HEADER));
    if (!authorized.ok) return c.json({ error: authorized.error }, 403);
    const owner = authorized.scope;
    await deps.authorizeSubmit?.(parsed.data.session_id, owner);
    // セッション (AI) が API で求める投入は self-automation。個人契約では投入しない (personal-contract-auto-stop.md)。
    return c.json(await deps.runtime.submit(owner, parsed.data, "self-automation"), 202);
  });
  app.get("/runs", async c => {
    const owner = await scope(c.req.query("session_id"));
    if (!owner) return c.json({ error: "cloud_active_session_required" }, 403);
    return c.json({ runs: await deps.runtime.list(owner) });
  });
  app.get("/runs/:id", async c => {
    if (!Id.safeParse(c.req.param("id")).success) return c.json({ error: "invalid_cloud_attempt_id" }, 400);
    const owner = await scope(c.req.query("session_id"));
    if (!owner) return c.json({ error: "cloud_active_session_required" }, 403);
    return c.json(await deps.runtime.status(owner, c.req.param("id")));
  });
  for (const action of ["collect", "reconcile", "observe"] as const) {
    app.post(`/runs/:id/${action}`, async c => {
      if (!Id.safeParse(c.req.param("id")).success) return c.json({ error: "invalid_cloud_attempt_id" }, 400);
      const schema = z.object({ session_id: z.string().min(1), ...(action === "reconcile" ? { remoteId: z.string().regex(/^[A-Za-z0-9_-]{1,206}$/).optional() } : {}) }).strict();
      const parsed = schema.safeParse(await c.req.json().catch(() => null));
      if (!parsed.success) return c.json({ error: "invalid_cloud_request" }, 400);
      const authorized = await scopeWithSessionSecret(parsed.data.session_id, c.req.header(SESSION_SECRET_HEADER));
      if (!authorized.ok) return c.json({ error: authorized.error }, 403);
      const owner = authorized.scope;
      const id = c.req.param("id");
      if (action === "collect") return c.json(await deps.runtime.collect(owner, id));
      if (action === "observe") return c.json(await deps.runtime.observe(owner, id));
      return c.json(await deps.runtime.reconcile(owner, id, (parsed.data as { remoteId?: string }).remoteId));
    });
  }
  app.get("/runs/:id/artifacts/:name", async c => {
    if (!Id.safeParse(c.req.param("id")).success) return c.json({ error: "invalid_cloud_attempt_id" }, 400);
    const owner = await scope(c.req.query("session_id"));
    if (!owner) return c.json({ error: "cloud_active_session_required" }, 403);
    const name = c.req.param("name");
    const data = await deps.runtime.download(owner, c.req.param("id"), name);
    c.header("Content-Type", "application/octet-stream");
    c.header("Content-Disposition", `attachment; filename="${name}"`);
    c.header("X-Content-Type-Options", "nosniff");
    return c.body(new Uint8Array(data));
  });

  // Batch fan-out. Accepted/kicked is not completion; stop halts new kicks only.
  app.post("/batches", async c => {
    if (!deps.batches) return c.json({ error: "cloud_batch_unavailable" }, 503);
    const parsed = BatchCreate.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_cloud_request" }, 400);
    const { session_id, ...definition } = parsed.data;
    const authorized = await scopeWithSessionSecret(session_id, c.req.header(SESSION_SECRET_HEADER));
    if (!authorized.ok) return c.json({ error: authorized.error }, 403);
    const owner = authorized.scope;
    await deps.authorizeSubmit?.(session_id, owner);
    return c.json(await deps.batches.create(owner, session_id, definition), 202);
  });
  app.get("/batches", async c => {
    if (!deps.batches) return c.json({ error: "cloud_batch_unavailable" }, 503);
    const parsed = BatchListQuery.safeParse(c.req.query());
    if (!parsed.success) return c.json({ error: "invalid_cloud_request" }, 400);
    const owner = await scope(parsed.data.session_id);
    if (!owner) return c.json({ error: "cloud_active_session_required" }, 403);
    return c.json({ batches: await deps.batches.list(owner, parsed.data.limit) });
  });
  app.get("/batches/:id", async c => {
    if (!deps.batches) return c.json({ error: "cloud_batch_unavailable" }, 503);
    if (!BatchId.safeParse(c.req.param("id")).success) return c.json({ error: "invalid_cloud_batch_id" }, 400);
    const owner = await scope(c.req.query("session_id"));
    if (!owner) return c.json({ error: "cloud_active_session_required" }, 403);
    return c.json(await deps.batches.status(owner, c.req.param("id")));
  });
  for (const action of ["stop", "tick"] as const) {
    app.post(`/batches/:id/${action}`, async c => {
      if (!deps.batches) return c.json({ error: "cloud_batch_unavailable" }, 503);
      if (!BatchId.safeParse(c.req.param("id")).success) return c.json({ error: "invalid_cloud_batch_id" }, 400);
      const parsed = SessionOnly.safeParse(await c.req.json().catch(() => null));
      if (!parsed.success) return c.json({ error: "invalid_cloud_request" }, 400);
      const authorized = await scopeWithSessionSecret(parsed.data.session_id, c.req.header(SESSION_SECRET_HEADER));
      if (!authorized.ok) return c.json({ error: authorized.error }, 403);
      const owner = authorized.scope;
      if (action === "stop") return c.json(await deps.batches.stop(owner, c.req.param("id")));
      await deps.authorizeSubmit?.(parsed.data.session_id, owner);
      deps.batches.startTick(owner, c.req.param("id"));
      return c.json(await deps.batches.status(owner, c.req.param("id")), 202);
    });
  }
  return app;
}
