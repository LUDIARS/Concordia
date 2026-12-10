import { getConnInfo } from "@hono/node-server/conninfo";
import { Hono, type Context } from "hono";
import { bodyLimit } from "hono/body-limit";
import { z } from "zod";
import { isPublicRequest, roleAllowed } from "../web-sso/policy.js";
import { CONFIRMATION_PAGE_SIZE } from "../taskflow/confirmation-repository.js";
import type { TriageRuntime } from "../taskflow/triage-runtime.js";

const DateParam = z.string().regex(/^\d{4}-\d{2}-\d{2}$/);
const Project = z.coerce.number().int().positive().max(Number.MAX_SAFE_INTEGER);
const Page = z.coerce.number().int().nonnegative().max(Math.floor(Number.MAX_SAFE_INTEGER / CONFIRMATION_PAGE_SIZE));
const Target = z.object({ taskId: z.string().min(1).max(128), revision: z.string().regex(/^[a-f0-9]{64}$/) });
const Decision = z.discriminatedUnion("action", [
  Target.extend({ action: z.literal("confirmed"), note: z.literal("") }).strict(),
  Target.extend({ action: z.literal("problem"), note: z.string().trim().min(1).max(1000) }).strict(),
]);
const Submit = z.object({ selections: z.array(Decision).min(1).max(CONFIRMATION_PAGE_SIZE) }).strict();

function isLocalAdmin(c: Context): boolean {
  const readHeader = (name: string) => c.req.header(name);
  const host = readHeader("host") ?? new URL(c.req.url).host;
  if (!/^(?:localhost|127\.0\.0\.1|\[::1\])(?::\d+)?$/i.test(host) || isPublicRequest("invalid.checksheet", readHeader)
    || ["forwarded", "x-forwarded-for", "x-forwarded-host"].some(readHeader)) return false;
  try {
    return ["127.0.0.1", "::1", "::ffff:127.0.0.1"].includes(getConnInfo(c).remote.address ?? "");
  } catch {
    return false;
  }
}

type ConfirmationEnv = { Variables: { actor: string } };

export function taskflowConfirmationsRouter(triage: Pick<TriageRuntime, "checksheet" | "confirmationPage" | "submitConfirmations">,
  localAdmin = isLocalAdmin): Hono<ConfirmationEnv> {
  const app = new Hono<ConfirmationEnv>();
  app.use("*", async (c, next) => {
    c.header("Cache-Control", "no-store");
    const identity = c.get("concordiaWebIdentity");
    if (identity ? !roleAllowed(identity.organizationRole) : !localAdmin(c)) {
      return c.json({ error: "管理者のみ確認できます。" }, 403);
    }
    if (c.req.method !== "GET") {
      const url = new URL(c.req.url);
      const expectedOrigin = `${identity ? "https:" : url.protocol}//${c.req.header("host") ?? url.host}`;
      if (c.req.header("sec-fetch-site") !== "same-origin" || c.req.header("origin") !== expectedOrigin) {
        return c.json({ error: "同じオリジンの Web 画面から送信してください。" }, 403);
      }
    }
    c.set("actor", identity ? `web:${identity.organizationId}:${identity.userId}` : "local-admin");
    await next();
  });
  app.get("/", async c => {
    const date = DateParam.optional().safeParse(c.req.query("date"));
    return date.success ? c.json({ sheet: await triage.checksheet(date.data) })
      : c.json({ error: "日付は YYYY-MM-DD で指定してください。" }, 400);
  });
  app.get("/:date/projects/:project", async c => {
    const date = DateParam.safeParse(c.req.param("date"));
    const project = Project.safeParse(c.req.param("project"));
    const page = Page.safeParse(c.req.query("page") ?? 0);
    if (!date.success || !project.success || !page.success) return c.json({ error: "一覧の指定が無効です。" }, 400);
    const items = await triage.confirmationPage(date.data, project.data, page.data);
    return items ? c.json({ items }) : c.json({ error: "プロジェクトの記録がありません。" }, 404);
  });
  app.post("/:date/projects/:project", bodyLimit({ maxSize: 128 * 1024 }), async c => {
    if (c.req.header("content-type")?.split(";")[0]?.trim().toLowerCase() !== "application/json") {
      return c.json({ error: "application/json が必要です。" }, 415);
    }
    const date = DateParam.safeParse(c.req.param("date"));
    const project = Project.safeParse(c.req.param("project"));
    const body = Submit.safeParse(await c.req.json().catch(() => null));
    if (!date.success || !project.success || !body.success
      || new Set(body.data.selections.map(item => item.taskId)).size !== body.data.selections.length) {
      return c.json({ error: "確認結果の指定が無効です。" }, 400);
    }
    const accepted = await triage.submitConfirmations(date.data, project.data, body.data.selections, c.get("actor"));
    return accepted === null ? c.json({ error: "この拠点では受け付けられません。" }, 409)
      : c.json({ accepted, skipped: body.data.selections.length - accepted }, 202);
  });
  return app;
}
