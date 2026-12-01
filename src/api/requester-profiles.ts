/**
 * /v1/requester-profiles — 依頼者メモ (投稿ユーザーごとのローカルな前提) の一覧・編集。
 *
 * loopback の管理 UI 専用。 中身をログ・イベントへ出さない (CC-DLG-INV-04)。
 * 公開ページの URL が登録され判定が無ければ、 相談の前に読んで級を持っておく (tech-consultation.md §3.2)。
 *
 * @implements spec/feature/dialogue-context.md §7
 * @implements SPEC-DLG-PROFILES
 * @implements SPEC-CONSULT-SKILL-SOURCE
 */

import { Hono } from "hono";
import { z } from "zod";
import type { RequesterIdentity, RequesterProfilesRepo } from "../db/requester-profiles-repo.js";
import { normalizeProfileUrl, type ProfileUrls } from "../dialogue/profile-urls.js";
import { ASSESSED_LEVELS, MAX_ASSESSMENT_FIELD_CHARS } from "../dialogue/skill-assessment.js";

const IdentitySchema = z.object({
  subsidiary_id: z.string().trim().min(1).max(120).nullable().default(null),
  platform: z.enum(["discord", "slack"]),
  platform_user_id: z.string().trim().min(1).max(64).regex(/^[A-Za-z0-9_-]+$/),
});

/** 空文字は消去。 それ以外は種類の合う公開 URL を保存する形にそろえる。 */
const profileUrl = (kind: keyof ProfileUrls) => z.string().max(500).transform((value, ctx) => {
  if (!value.trim()) return "";
  const found = normalizeProfileUrl(value);
  if (found?.kind === kind) return found.url;
  ctx.addIssue({ code: "custom", message: `invalid_${kind}_url` });
  return z.NEVER;
});
const assessmentText = z.string().max(MAX_ASSESSMENT_FIELD_CHARS).optional();

const FieldsSchema = z.object({
  display_name: z.string().max(100).optional(),
  skill_level: z.string().max(200).optional(),
  role_title: z.string().max(200).optional(),
  activities: z.string().max(4_000).optional(),
  notes: z.string().max(8_000).optional(),
  github_url: profileUrl("github").optional(),
  portfolio_url: profileUrl("portfolio").optional(),
  assessed_level: z.enum(["", ...ASSESSED_LEVELS]).optional(),
  assessment_strengths: assessmentText,
  assessment_concerns: assessmentText,
  assessment_ai_assistance: assessmentText,
  assessment_basis: assessmentText,
  assessment_source: z.enum(["", "public_code", "portfolio", "report"]).optional(),
});

/**
 * 判定を書き込むときは、 級・根拠・由来をそろえる (根拠と由来の無い級を作らない)。
 * 3 つとも空で渡すと判定を消す。
 */
const PutSchema = IdentitySchema.merge(FieldsSchema).strict().superRefine((body, ctx) => {
  const writesAssessment = Object.keys(body).some((key) => key.startsWith("assessment_") || key === "assessed_level");
  const clears = body.assessed_level === "" && body.assessment_basis === "" && body.assessment_source === "";
  if (writesAssessment && !clears
    && (body.assessed_level === undefined || !body.assessment_basis || !body.assessment_source)) {
    ctx.addIssue({ code: "custom", message: "assessment_requires_level_basis_source" });
  }
});

export function requesterProfilesRouter(deps: {
  repo: RequesterProfilesRepo;
  /** 登録した公開ページを裏で読む。 未配線なら相談の受付で読む。 */
  assess?(identity: RequesterIdentity): Promise<unknown>;
}): Hono {
  const app = new Hono();

  app.get("/", (c) => {
    // 無指定は本社。 子会社は明示 query のみ (/v1/teams と同じ)。
    const subsidiaryId = c.req.query("subsidiary_id")?.trim() || null;
    return c.json({ profiles: deps.repo.list(subsidiaryId) });
  });

  app.put("/", async (c) => {
    const parsed = PutSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_profile", detail: parsed.error.flatten() }, 400);
    const { subsidiary_id, platform, platform_user_id, ...fields } = parsed.data;
    const identity = { subsidiary_id, platform, platform_user_id };
    const profile = deps.repo.upsert(identity, fields);
    const registeredPage = Boolean(fields.github_url || fields.portfolio_url);
    if (registeredPage && profile.assessed_at === null) void deps.assess?.(identity);
    return c.json({ profile });
  });

  app.delete("/:id", (c) => (deps.repo.delete(c.req.param("id"))
    ? c.json({ ok: true })
    : c.json({ error: "profile_not_found" }, 404)));

  return app;
}
