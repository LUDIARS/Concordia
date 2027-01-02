/**
 * /v1/delegation API.
 * spec/delegation.md §5.
 */

import { Hono } from "hono";
import { internalAgentSelectionRouter } from "./internal-agent-selection.js";
import { z } from "zod";
import { RemainingSchema, StatusSchema } from "../delegation/status-schema.js";
import type { TaskStore } from "../taskflow/store.js";
import { injectDecompositionWhenMissing } from "../taskflow/decompose-inject.js";
import type { PendingQuestionProbe } from "../control/pending-question-blocker.js";
import { randomUUID } from "node:crypto";
import {
  DELEGATION_PROVIDERS,
  DELEGATION_CATEGORIES,
  PARTIAL_REQUEUE_CLAIM_ERROR,
  REVIEW_ONLY_UNFINISHED_RUN_ERROR,
  type DelegationRepo,
  type DelegationRunRow,
  type DelegationProvider,
  type DelegationCategory,
  type DelegationTemplateOverrideRow,
  type DelegationTemplateOverrideScopeKind,
  parseRuntimeOptions,
  DELEGATION_RUN_STATUSES,
  type DelegationRunStatus,
} from "../db/delegation-repo.js";
import { clampListLimit } from "../db/list-limit.js";
import { withSlimMetadata } from "./sessions/metadata-slim.js";
import { TEMPLATE_OVERRIDE_PATCH_KEYS } from "../delegation/template-overrides.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { PrRecordsRepo } from "../db/pr-records-repo.js";
import type { SessionRow } from "../shared/types.js";
import type { DelegationService } from "../delegation/service.js";
import { parsePortable, templateToPortable } from "../delegation/portable.js";
import { delegationOptionSuggestions } from "../control/provider-preset.js";
import { eventBus } from "../events.js";
import { invalidateDelegationTemplateCache } from "../discord/delegation-template-cache.js";
import { validateForumTemplateTags, type ForumTemplateTagSource } from "../discord/forum-template-tags.js";
import {
  buildDelegationInjectText,
  buildDelegationQuestionRelayText,
  buildDelegationStatusNotification,
  normalizeDelegationStatus,
} from "../delegation/coordination.js";
import {
  MAX_PARTIAL_REQUEUE_DEPTH,
  requeueDepth,
  requeuePartialRun,
  rootRunId,
} from "../delegation/partial-requeue.js";
import { scanFinishedRuns } from "../delegation/finished-run-reaper.js";
import { isWaitOnlyPartial, notifiedStatus, runAfterRecorded } from "../delegation/status-followups.js";
import { planUnmetAcceptance } from "../delegation/unmet-acceptance.js";
import type { AugurAcceptanceItem } from "../delegation/augur-acceptance.js";
import { parseContractMetadata } from "../contract/schema.js";
import { contractAppliesToDelegation } from "../contract/delegation-target-scope.js";
import { resolveDelegationWorkTarget } from "../contract/delegation-explicit-target.js";
import { delegationBranchSource } from "../delegation/auto-branch-name.js";
import { emitDelegationRunChanged } from "../delegation/run-events.js";
import { commitForRun, commitFromRequestFile } from "../delegation/commit-broker.js";
import { COMMIT_REQUEST_SHAPE_HINT, parseCommitRequest } from "../delegation/commit-request.js";
import { createChildLogger } from "../shared/logger.js";
import { findGarbledReportFields, GARBLED_REPORT_HINT } from "../delegation/report-encoding.js";
import { DelegationRunSessionReadModel, legacyLinkTargetRepo } from "../delegation/run-session-read-model.js";
import {
  MERGED_PR_SUBSTITUTABLE_REASONS,
  verifyBranchExemptCompletion,
  verifyCompletionEvidence,
  type CompletionEvidenceVerdict,
} from "../delegation/completion-evidence.js";
import { describeRunStatusForQuery, resolveCompletionEvidencePolicy } from "../delegation/status-report-policy.js";
import { continuationAnswerContext } from "../delegation/continuation-answers.js";
import type { DiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import { guardSidecarInvoke, recordSidecarLaunch, type SidecarInvokeGuardPorts } from "../delegation/sidecar/invoke-guard.js";
import { reviewSidecarReturn } from "../delegation/sidecar/return-contract.js";
import { ASTRA_WITH_SIDECAR_PROFILE, isSidecarParentMetadata } from "../delegation/sidecar/profile.js";
import { parseSidecarPacket,sidecarRequestKey } from "../delegation/sidecar/packet.js";
import { continueResidentSidecar,prepareResidentChild,type ResidentSidecarPorts } from "../delegation/sidecar/resident-service.js";
import { reconcileResidentSidecars,closeResidentSidecar } from "../delegation/sidecar/resident-runtime.js";
import { readResidentMarker } from "../delegation/sidecar/lifecycle-policy.js";
import { REQUEST_KEY_MAX, requestKeyRunId } from "../delegation/request-key.js";

import { readSubsidiaryId } from "../shared/subsidiary-id.js";
import { mergeTaskflowReference, TASKFLOW_REFERENCE } from "../delegation/work-key.js";
import { siteCategoryDefaultsRouter } from "./delegation-site-category-defaults.js";
import { requestLaunchOrigin } from "./launch-origin-request.js";
import { resolveDelegationOrigin } from "../personal-contract/delegation-origin.js";
import { readTendentiaInvoke } from "./tendentia-grok-invoke.js";
import {
  SESSION_SECRET_HEADER,
  stripSecretSessionMetadata,
  verifySessionSecret,
} from "../personal-contract/session-secret.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";

const commitLogger = createChildLogger("delegation-commit");
const statusLogger = createChildLogger("delegation-status");

const CALL_NAME_RE = /^[a-z][a-z0-9_-]{0,63}$/;

const InputSchemaItemSchema = z.object({
  name: z.string().regex(/^[a-zA-Z_][a-zA-Z0-9_]*$/),
  type: z.enum(["string", "number", "boolean"]),
  required: z.boolean(),
  description: z.string().optional(),
  default: z.union([z.string(), z.number(), z.boolean()]).optional(),
});

// 作成時は call_name / title / prompt_template を空欄でも受け付ける (下書き許容)。
//   - call_name 空/不正 → title からスラッグ化、 無理なら `tpl-<random>` を自動採番。
//   - title 空 → call_name で埋める。
//   - prompt_template 空 → 空文字のまま保存可 (invoke 時に context だけ載る)。
const CreateTemplateSchema = z.object({
  call_name: z.string().max(64).optional(),
  title: z.string().max(200).optional(),
  description: z.string().max(2000).optional(),
  target_provider: z.enum(DELEGATION_PROVIDERS as unknown as [DelegationProvider, ...DelegationProvider[]]),
  model: z.string().max(120).nullable().optional(),
  runtime_options: z.record(z.unknown()).optional(),
  prompt_template: z.string().max(20000).optional(),
  input_schema: z.array(InputSchemaItemSchema).optional(),
  default_cwd: z.string().nullable().optional(),
  project: z.string().max(200).nullable().optional(),
  is_active: z.boolean().optional(),
  emoji: z.string().max(8).optional(),
  call_only: z.boolean().optional(),
  forum_tag: z.boolean().optional(),
  review_only: z.boolean().optional(),
  category: z.enum(DELEGATION_CATEGORIES as unknown as [DelegationCategory, ...DelegationCategory[]]).optional(),
  sort_order: z.number().int().optional(),
});

const PatchTemplateSchema = z.object({
  title: z.string().max(200).optional(),
  description: z.string().max(2000).optional(),
  target_provider: z.enum(DELEGATION_PROVIDERS as unknown as [DelegationProvider, ...DelegationProvider[]]).optional(),
  model: z.string().max(120).nullable().optional(),
  runtime_options: z.record(z.unknown()).optional(),
  prompt_template: z.string().max(20000).optional(),
  input_schema: z.array(InputSchemaItemSchema).optional(),
  default_cwd: z.string().nullable().optional(),
  project: z.string().max(200).nullable().optional(),
  is_active: z.boolean().optional(),
  emoji: z.string().max(8).optional(),
  call_only: z.boolean().optional(),
  forum_tag: z.boolean().optional(),
  review_only: z.boolean().optional(),
  category: z.enum(DELEGATION_CATEGORIES as unknown as [DelegationCategory, ...DelegationCategory[]]).optional(),
  sort_order: z.number().int().optional(),
});

const RuntimeOptionsJsonSchema = z.string().max(20000).refine((raw) => {
  try {
    const parsed: unknown = JSON.parse(raw);
    return parsed !== null && typeof parsed === "object" && !Array.isArray(parsed);
  } catch {
    return false;
  }
}, "runtime_options_json must be a JSON object");

const TemplateOverrideSchema = z.object({
  scope_kind: z.enum(["platform", "site"] as [DelegationTemplateOverrideScopeKind, DelegationTemplateOverrideScopeKind]),
  scope_key: z.string().min(1).max(128),
  patch: z.object({
    target_provider: z.enum(DELEGATION_PROVIDERS as unknown as [DelegationProvider, ...DelegationProvider[]]).optional(),
    model: z.string().max(120).nullable().optional(),
    default_cwd: z.string().nullable().optional(),
    runtime_options_json: RuntimeOptionsJsonSchema.optional(),
    is_active: z.union([z.boolean(), z.number().int().min(0).max(1)]).transform((value) => value === true || value === 1 ? 1 : 0).optional(),
  }).strict(),
  is_active: z.boolean().optional(),
});

/** @implements SPEC-DELEGATION-TEMPLATE-OVERRIDES */
function serializeTemplateOverride(row: DelegationTemplateOverrideRow) {
  const { patch_json, ...override } = row;
  return { ...override, patch: safeJsonParse(patch_json, {}), is_active: row.is_active === 1 };
}

/** title 等を call_name スラッグへ。 [a-z][a-z0-9_-]{0,63} に収まらなければ空文字を返す。 */
function slugifyCallName(raw: string): string {
  const s = raw.toLowerCase().replace(/[^a-z0-9_-]+/g, "-").replace(/^-+|-+$/g, "").slice(0, 64);
  return CALL_NAME_RE.test(s) ? s : "";
}

/** 空/不正な call_name を、 title スラッグ → ランダムの順で一意に解決する。 */
async function resolveCallName(repo: DelegationRepo, raw: string | undefined, title: string | undefined): Promise<string> {
  const trimmed = (raw ?? "").trim();
  let base = CALL_NAME_RE.test(trimmed) ? trimmed : slugifyCallName(title ?? "");
  if (!base) base = `tpl-${randomUUID().slice(0, 8)}`;
  if (!await repo.findTemplateByCallName(base)) return base;
  // 衝突時は -2, -3, … を足す (それでも埋まればランダム)。
  for (let i = 2; i <= 50; i++) {
    const cand = `${base}-${i}`.slice(0, 64);
    if (!await repo.findTemplateByCallName(cand)) return cand;
  }
  return `tpl-${randomUUID().slice(0, 8)}`;
}

/*
 * HTTP の委託 API から来た起動の起点は resolveDelegationOrigin (personal-contract/delegation-origin.ts) で決める。
 * 管理トークン・内部トークン付きの持ち主の操作、または持ち主本人のセッションからの委託 (個人の依頼) は self。
 * それ以外 (親の無い呼び出し・無人起動の親・子会社) は self-automation で、個人契約では起動しない
 * (spec/feature/personal-contract-auto-stop.md)。body の起点の自己申告は使わない。
 */

const InvokeSchema = z.object({
  model_tier: z.enum(["ultra", "high", "medium", "low"]).optional(),
  call_name: z.string().regex(CALL_NAME_RE),
  args: z.record(z.unknown()).default({}),
  cwd: z.string().optional(),
  branch: z.string().optional(),
  worktree: z.boolean().optional(),
  /** 初回プロンプト末尾に追記する任意の追加指示（render とは別経路）。 */
  extra_prompt: z.string().max(20000).optional(),
  memory_links: z.array(z.string().max(500)).max(20).optional(),
  triggered_by: z.string().max(120).optional(),
  parent_session_id: z.string().max(128).optional(),
  /**
   * 子会社 (subsidiary) Bot 由来の invoke なら子会社 id。 spawn したセッションの
   * metadata.subsidiary_id へ焼き込まれ、 本社/子会社 Bot の可視範囲判定
   * (ownsSession) に使われる。 discord/commands/spawn.ts (/v1/admin/spawn-session
   * 経由) と同じ trust boundary (loopback 自己呼び出し) で運ぶ。
   */
  subsidiary_id: z.string().trim().min(1).max(120).optional().nullable(),
  /** 実装タスクを載せる Actio チーム (プロジェクトの登録 teamIds のいずれか)。 */
  actio_team_id: z.string().trim().min(1).max(120).optional().nullable(),
  /** 続ける Actio task (`actio:<id>`)。渡すと新しい task を作らずこの task に run を結びつける。 */
  taskflow_reference: z.string().regex(TASKFLOW_REFERENCE).optional(),
  /** 同一キー。 同じキーの invoke は新しい run を作らず既存の run と状態を返す (request-key.ts)。 */
  request_key: z.string().trim().min(1).max(REQUEST_KEY_MAX).optional(),
  /** 起動する部署 id (spec/feature/departments.md §5)。 所有会社・廃止を service が検証する。 */
  department: z.string().trim().min(1).max(120).optional().nullable(),
  project: z.string().max(120).optional().nullable(),
  requester_discord_user_id: z.string().regex(/^\d{5,32}$/).optional().nullable(),
  source_discord_guild_id: z.string().regex(/^\d{5,32}$/).optional().nullable(),
  source_discord_channel_id: z.string().regex(/^\d{5,32}$/).optional().nullable(),
  spawn: z.boolean().optional(),
  options: z.record(z.unknown()).optional(),
  overrides: z.object({
    model: z.string().max(120).nullable().optional(),
    provider: z.enum(DELEGATION_PROVIDERS as unknown as [DelegationProvider, ...DelegationProvider[]]).optional(),
    reasoning_effort: z.string().max(32).optional(),
  }).optional(),
});

const REVISOR_WAIT_REMAINING = /(Revisor|マージ|merge).*(待|審査|pending|wait)/i;

function isWaitRemaining(item: z.infer<typeof RemainingSchema>): boolean {
  return item.kind === "wait"
    || (item.kind === undefined && REVISOR_WAIT_REMAINING.test(`${item.title} ${item.note ?? ""}`));
}

function partialRequeueMaxDepth(): number {
  const raw = process.env.CONCORDIA_PARTIAL_REQUEUE_MAX_DEPTH;
  if (raw === undefined || raw.trim() === "") return 2;
  const configured = Number(raw);
  return Number.isSafeInteger(configured) && configured >= 0
    ? Math.min(configured, MAX_PARTIAL_REQUEUE_DEPTH)
    : 2;
}

const RunInjectSchema = z.object({
  text: z.string().min(1).max(4000),
});

const RunCommitSchema = z.object({
  message: z.string().min(1).max(8000),
  paths: z.array(z.string().min(1).max(1000)).max(200).optional(),
});

export interface DelegationApiDeps {
  /** 管理トークン (持ち主の WebUI 操作)。一致した invoke は持ち主本人の起動 (self)。 */
  adminActorToken?: string | null;
  /** Tendentia 呼び出し元トークン。未設定なら Tendentia の委託を受けない (fail-closed)。 */
  tendentiaCallerToken?: string | null;
  /** 内部トークン。これが付いた要求の行為者 (requester_discord_user_id) だけを起点の判定に使う。 */
  internalActorToken?: string | null;
  /** 行為者が持ち主かの判定器。 */
  inputAuthority?: InputAuthorityResolver;
  /** セッション秘密・本人印の強制検証フラグ (設定レジストリ session.enforce_session_secret、既定 false)。 */
  enforceSessionSecret?: () => boolean;
  residents?: ResidentSidecarPorts;
  answeredQuestions?: Pick<DiscordPendingQuestionsRepo, "listAnsweredBySession">;
  /** 委託子承認 API (項目9) の質問基盤。未注入なら承認 API は 503。 */
  approvalQuestions?: Pick<DiscordPendingQuestionsRepo,
    "insert" | "findById" | "findByProviderRequest" | "markAnswered" | "markAnsweredOther" | "markEscalated">;
  repo: DelegationRepo;
  service: DelegationService;
  sessions?: SessionsRepo;
  /** 子セッションが作成した PR の完了証跡を確認する読み口。 */
  prs?: PrRecordsRepo;
  /** 実行キュー (未注入ならキュー機能は生えない)。 */
  queue?: {
    maxConcurrency: () => number;
    activeCount: () => Promise<number>;
    queuedCount: () => Promise<number>;
    position: (runId: string) => Promise<number | null>;
    drain: () => Promise<void>;
  };
  /** 同時実行上限の永続化先 (AdminState)。 */
  adminState?: {
    getDelegationMaxConcurrency: () => number;
    setDelegationMaxConcurrency: (value: number) => Promise<void>;
    getDelegationFinishedRunGraceSec?: () => number;
  };
  taskStore?: TaskStore;
  /** 未回答の質問があるセッションには自動 inject を送らない (blocker)。 */
  hasPendingQuestion?: PendingQuestionProbe;
  /** 委託先へ配る協調 API のベース URL。 */
  concordiaUrl?: string;
  /**
   * Augur CLI (`<root>/Augur/bin/augur.mjs`) を探すワークスペースルート群。
   * 契約ファイルを置いた委託の完了証跡 (acceptance 突合) の解決に使う。
   */
  workspaceRoots?: () => string[];
  onTaskflowCompleted?: (run: DelegationRunRow) => Promise<void>;
  syncForumTags?: (templates: Awaited<ReturnType<DelegationRepo["listTemplates"]>>) => Promise<{ forum_id: string; tags: string[] }>;
  /** Astra With Sidecar の起動ガード。 未注入なら Sidecar の制限は掛からない。 */
  sidecar?: SidecarInvokeGuardPorts;
}

const QueueSettingsSchema = z.object({
  /** 0 = 無制限 (キュー無効)。 */
  max_concurrency: z.number().int().min(0).max(64),
});

export function delegationRouter(deps: DelegationApiDeps): Hono {
  const app = new Hono();
  app.get("/sidecar/residents/:parent",async (c) => {
    const child = await deps.residents?.residents.findByParent(c.req.param("parent"));
    return child ? c.json(child) : c.json({error:"resident_not_found"},404);
  });
  app.post("/sidecar/residents/:parent/close",async (c) => {
    const body = z.object({ generation:z.string().min(1) }).strict().safeParse(await c.req.json().catch(() => null));
    if (!body.success) return c.json({error:"invalid_body"},400);
    const child = await deps.residents?.residents.findByParent(c.req.param("parent"));
    if (!child || !deps.residents) return c.json({error:"resident_not_found"},404);
    if (body.data.generation !== child.generation) return c.json({error:"generation_conflict"},409);
    await closeResidentSidecar(deps.residents,child,"explicit_stop");
    return c.json({ok:true,state:"closing"},202);
  });

  // ---- 委託子承認 API (項目9、spec/feature/delegation-coordination.md §5) ----
  // 子の権限承認・確認は親一次受け。pending question 基盤に載せ、人間へは
  // 親が escalate したときだけ上げる。parent_session_id の照合は既存 delegation API と
  // 同じ loopback 信頼境界の中での名乗り確認であり、強い認証ではない。
  const ApprovalRequestSchema = z.object({
    question: z.string().trim().min(1).max(4000),
    options: z.array(z.string().trim().min(1).max(200)).min(2).max(8).optional(),
    request_id: z.string().trim().min(1).max(200).optional(),
  }).strict();
  const ApprovalDecisionSchema = z.object({
    parent_session_id: z.string().trim().min(1).max(200),
    decision: z.enum(["approve", "reject", "escalate"]),
    note: z.string().trim().max(2000).optional(),
  }).strict();

  async function approvalContext(runId: string, qidRaw: string) {
    const run = await deps.repo.findRun(runId);
    if (!run || !run.child_session_id || !run.parent_session_id) return null;
    const qid = Number(qidRaw);
    if (!Number.isSafeInteger(qid) || qid <= 0) return null;
    const row = await deps.approvalQuestions!.findById(qid);
    if (!row || row.session_id !== run.child_session_id || row.parent_session_id !== run.parent_session_id) return null;
    return { run, row };
  }
  function approvalStatus(row: { answered_at: number | null; answer_text: string | null; escalated_at: number | null; closed_at?: number | null }) {
    if (row.answered_at != null) {
      return row.answer_text?.startsWith("承認") ? "approved" : row.answer_text?.startsWith("却下") ? "rejected" : "answered";
    }
    if (row.closed_at != null) return "closed";
    return row.escalated_at != null ? "escalated_to_human" : "pending_parent";
  }

  app.post("/runs/:id/approval", async (c) => {
    if (!deps.approvalQuestions) return c.json({ error: "approval_unavailable" }, 503);
    const run = await deps.repo.findRun(c.req.param("id"));
    if (!run) return c.json({ error: "run_not_found" }, 404);
    if (!run.child_session_id || !run.parent_session_id) {
      return c.json({ error: "run_has_no_parent_child", detail: "親子セッションの揃った委託 run だけが承認を要求できます" }, 409);
    }
    const parsed = ApprovalRequestSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_approval_request", detail: parsed.error.flatten() }, 400);
    const options = parsed.data.options ?? ["承認", "却下"];
    if (parsed.data.request_id) {
      const existing = await deps.approvalQuestions.findByProviderRequest(run.child_session_id, `approval:${parsed.data.request_id}`);
      if (existing) {
        if (existing.question !== parsed.data.question || existing.parent_session_id !== run.parent_session_id) {
          return c.json({ error: "approval_request_conflict" }, 409);
        }
        return c.json({ approval_id: existing.id, status: approvalStatus(existing), duplicate: true }, 200);
      }
    }
    const row = await deps.approvalQuestions.insert({
      session_id: run.child_session_id,
      kind: "plan_approval",
      providerRequestId: parsed.data.request_id ? `approval:${parsed.data.request_id}` : null,
      question: parsed.data.question,
      options,
      parentSessionId: run.parent_session_id,
    });
    const ts = Math.floor(Date.now() / 1000);
    const text = buildDelegationQuestionRelayText({
      runId: run.id, childSessionId: run.child_session_id, questionId: row.id,
      question: row.question, options,
    });
    const source = `delegation:${run.id}:approval`;
    await deps.sessions?.appendEvent({ session_id: run.parent_session_id, ts, kind: "inject", payload: { text, source } });
    eventBus.emit({ type: "session.inject", target_session_id: run.parent_session_id, text, source, ts });
    return c.json({ approval_id: row.id, status: "pending_parent" }, 201);
  });

  app.get("/runs/:id/approval/:qid", async (c) => {
    if (!deps.approvalQuestions) return c.json({ error: "approval_unavailable" }, 503);
    const ctx = await approvalContext(c.req.param("id"), c.req.param("qid"));
    if (!ctx) return c.json({ error: "approval_not_found" }, 404);
    return c.json({
      approval_id: ctx.row.id,
      status: approvalStatus(ctx.row),
      question: ctx.row.question,
      answer_text: ctx.row.answer_text,
      answered_at: ctx.row.answered_at,
      escalated_at: ctx.row.escalated_at,
    });
  });

  app.post("/runs/:id/approval/:qid/decision", async (c) => {
    if (!deps.approvalQuestions) return c.json({ error: "approval_unavailable" }, 503);
    const parsed = ApprovalDecisionSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_approval_decision", detail: parsed.error.flatten() }, 400);
    const ctx = await approvalContext(c.req.param("id"), c.req.param("qid"));
    if (!ctx) return c.json({ error: "approval_not_found" }, 404);
    const { run, row } = ctx;
    // 決められるのは親だけ。子自身・別セッションの名乗りは受けない。
    if (parsed.data.parent_session_id !== run.parent_session_id) {
      return c.json({ error: "not_the_parent", detail: "委託の親セッションだけが承認を決められます" }, 403);
    }
    if (row.answered_at != null) {
      return c.json({ error: "already_decided", status: approvalStatus(row), answer_text: row.answer_text }, 409);
    }
    if (row.closed_at != null) return c.json({ error: "approval_closed" }, 409);
    const ts = Math.floor(Date.now() / 1000);
    if (parsed.data.decision === "escalate") {
      const { escalateQuestionToHuman } = await import("../control/question-escalation.js");
      const { parsePendingQuestionOptions } = await import("../db/discord-repo.js");
      if (!deps.sessions) return c.json({ error: "approval_unavailable" }, 503);
      const escalated = await escalateQuestionToHuman(
        {
          repo: deps.sessions,
          questions: deps.approvalQuestions,
          delegation: { findRunByChildSession: async () => ({ id: run.id }) },
        },
        {
          id: row.id, session_id: row.session_id, question: row.question,
          options: parsePendingQuestionOptions(row.options_json),
          parent_session_id: row.parent_session_id,
          kind: "plan_approval",
          provider_request_id: row.provider_request_id,
        },
        parsed.data.note ?? null,
      );
      return c.json({ approval_id: row.id, status: "escalated_to_human", duplicate: !escalated }, escalated ? 200 : 200);
    }
    const answerText = parsed.data.decision === "approve"
      ? `承認${parsed.data.note ? `: ${parsed.data.note}` : ""}`
      : `却下${parsed.data.note ? `: ${parsed.data.note}` : ""}`;
    try {
      await deps.approvalQuestions.markAnsweredOther(row.id, answerText);
    } catch {
      const fresh = await deps.approvalQuestions.findById(row.id);
      return c.json({ error: "already_decided", status: fresh ? approvalStatus(fresh) : "answered", answer_text: fresh?.answer_text ?? null }, 409);
    }
    eventBus.emit({
      type: "question.answered", target_session_id: run.child_session_id!,
      question_id: row.id, answer_index: -1, answer_text: answerText, ts,
    });
    await deps.sessions?.appendEvent({
      session_id: run.child_session_id!, ts, kind: "question_answered",
      payload: { question_id: row.id, answer_text: answerText, via: "delegation_approval", parent_session_id: run.parent_session_id },
    });
    return c.json({ approval_id: row.id, status: parsed.data.decision === "approve" ? "approved" : "rejected" });
  });
  app.route("/internal-agent-selection", internalAgentSelectionRouter(deps.repo));

  function invalidateTemplates(
    action: "create" | "import" | "duplicate" | "patch" | "delete",
    row: Awaited<ReturnType<DelegationRepo["findTemplate"]>> | null,
  ): void {
    invalidateDelegationTemplateCache();
    eventBus.emit({
      type: "delegation.templates_changed",
      action,
      template_id: row?.id ?? null,
      call_name: row?.call_name ?? null,
      ts: Math.floor(Date.now() / 1000),
    });
  }
  app.route("/site-category-defaults", siteCategoryDefaultsRouter({ repo: deps.repo, onTemplateChanged: (row) => invalidateTemplates("patch", row) }));

  // mutating endpoint は bearer token を要求しない。 Concordia は loopback
  // (既定 127.0.0.1:11111) 限定で動き、 /v1/admin/* と同じ信頼境界に乗る。
  // 以前は spawn token を要求していたが、 同じ loopback サービス内で Monitor の
  // spawn は token-free・Delegation CRUD だけ token 必須という非対称が混乱の元
  // (token 未貼付で Save できない) だったため撤廃。

  function serializeTemplate(row: Awaited<ReturnType<DelegationRepo["findTemplate"]>>) {
    if (!row) return row;
    return {
      ...row,
      input_schema: safeJsonParse(row.input_schema, []),
      is_active: row.is_active === 1,
      call_only: row.call_only === 1,
      forum_tag: row.forum_tag === 1,
      review_only: row.review_only === 1,
      default_options: parseRuntimeOptions(row.runtime_options_json),
      runtime_options: delegationOptionSuggestions(row.target_provider, row.model),
    };
  }

  async function serializeRun(row: Awaited<ReturnType<DelegationRepo["findRun"]>>, linkedSessions: SessionRow[] = []) {
    if (!row) return row;
    const queuePosition = row.status === "queued" ? ((await deps.queue?.position(row.id)) ?? null) : null;
    const args = safeJsonParse(row.args_json, {});
    return {
      ...row,
      args,
      spawn_command: row.spawn_command ? safeJsonParse(row.spawn_command, []) : null,
      // 自動命名した branch か (Actio 31556a85)。 列を増やさず spawn_branch と run id から導出する。
      spawn_branch_source: delegationBranchSource(row.spawn_branch ?? null, row.id),
      // queued の待ち順 (1 始まり)。 それ以外は null。 起動入力 (payload) は内部専用なので返さない。
      queue_position: queuePosition,
      queue_payload_json: undefined,
      sessions: linkedSessions.map(serializeLinkedSession),
    };
  }

  /**
   * 一覧向けの run。 単体取得でしか読まない重量フィールドを外す。
   * - rendered_prompt: プロンプト全文 (GET /v1/delegation/runs/:id にある)
   * - args_json: 直上の args と同じ内容の生 JSON 文字列 (二重計上)
   * リンク session の metadata もプロンプト全文級キーを落とす。
   */
  async function serializeRunForList(
    row: Awaited<ReturnType<DelegationRepo["findRun"]>>,
    linkedSessions: SessionRow[] = [],
  ) {
    const full = await serializeRun(row, linkedSessions);
    if (!full) return full;
    return {
      ...full,
      rendered_prompt: undefined,
      args_json: undefined,
      sessions: full.sessions.map(withSlimMetadata),
    };
  }

  async function validateForumTagCandidate(candidate: ForumTemplateTagSource, replacingId?: string): Promise<string | null> {
    const existing = (await deps.repo
      .listTemplates({ includeInactive: true }))
      .filter((row) => row.id !== replacingId);
    const validation = validateForumTemplateTags([...existing, candidate]);
    return validation.ok ? null : validation.error ?? "invalid forum_tag template";
  }

  // ── GET endpoints (no auth) ───────────────────────────────
  // ?category=employee|freelancer|parttimer で雇用形態カテゴリを絞り込める (省略時は全件)。
  // 不正な値は無言で全件へフォールバックせず 400 を返す (設定不備の無言フォールバック禁止)。
  function categoryFilter(c: { req: { query: (k: string) => string | undefined } }):
    | { ok: true; category: DelegationCategory | null }
    | { ok: false } {
    const raw = (c.req.query("category") ?? "").trim();
    if (!raw) return { ok: true, category: null };
    if ((DELEGATION_CATEGORIES as readonly string[]).includes(raw)) {
      return { ok: true, category: raw as DelegationCategory };
    }
    return { ok: false };
  }

  app.get("/templates", async (c) => {
    const filter = categoryFilter(c);
    if (!filter.ok) return c.json({ error: "invalid_category", allowed: DELEGATION_CATEGORIES }, 400);
    const rows = await deps.repo.listTemplates({ includeInactive: false });
    const filtered = filter.category ? rows.filter((r) => r.category === filter.category) : rows;
    return c.json({ templates: filtered.map(serializeTemplate) });
  });

  app.get("/templates/all", async (c) => {
    const filter = categoryFilter(c);
    if (!filter.ok) return c.json({ error: "invalid_category", allowed: DELEGATION_CATEGORIES }, 400);
    const rows = await deps.repo.listTemplates({ includeInactive: true });
    const filtered = filter.category ? rows.filter((r) => r.category === filter.category) : rows;
    return c.json({ templates: filtered.map(serializeTemplate) });
  });

  app.get("/templates/:identifier", async (c) => {
    const id = c.req.param("identifier");
    const row = await deps.repo.findTemplate(id) ?? await deps.repo.findTemplateByCallName(id);
    if (!row) return c.json({ error: "not_found" }, 404);
    return c.json({ template: serializeTemplate(row) });
  });

  app.get("/templates/:identifier/overrides", async (c) => {
    const row = await deps.repo.findTemplate(c.req.param("identifier")) ?? await deps.repo.findTemplateByCallName(c.req.param("identifier"));
    if (!row) return c.json({ error: "not_found" }, 404);
    return c.json({ overrides: (await deps.repo.listTemplateOverrides(row.id)).map(serializeTemplateOverride) });
  });

  // 1 つの delegation を可搬 JSON で書き出す (コピー用)。 id でも call_name でも引ける。
  app.get("/templates/:identifier/export", async (c) => {
    const id = c.req.param("identifier");
    const row = await deps.repo.findTemplate(id) ?? await deps.repo.findTemplateByCallName(id);
    if (!row) return c.json({ error: "not_found" }, 404);
    return c.json({ delegation: templateToPortable(row) });
  });

  // ?status= は SQL 側で絞る。 不正値は無言で全件へ倒さず 400。
  app.get("/runs", async (c) => {
    const limit = clampListLimit(c.req.query("limit"), 100);
    const parentSession = (c.req.query("parent_session") ?? "").trim();
    const statusRaw = (c.req.query("status") ?? "").trim();
    if (statusRaw && !(DELEGATION_RUN_STATUSES as readonly string[]).includes(statusRaw)) {
      return c.json(
        { error: "invalid_status", allowed: DELEGATION_RUN_STATUSES },
        400,
      );
    }
    const status = (statusRaw || undefined) as DelegationRunStatus | undefined;
    const rows = parentSession
      ? await deps.repo.listRunsByParentSession(parentSession, limit, status)
      : await deps.repo.recentRuns(limit, status);
    const runsWithArgs = rows.map((row) => ({
      row,
      args: safeJsonParse<Record<string, unknown>>(row.args_json, {}),
    }));
    // 表示する run の分の session だけを索引で引く (全 session の走査をしない、 FS-13)。
    const sessions = await deps.sessions?.listDelegationSessionsForRuns(runsWithArgs.map(({ row, args }) => ({
      id: row.id,
      child_session_id: row.child_session_id,
      call_name: row.call_name,
      created_at: row.created_at,
      usesLegacyLink: legacyLinkTargetRepo(args) !== null,
    }))) ?? [];
    const sessionReadModel = new DelegationRunSessionReadModel(sessions);
    return c.json({
      runs: await Promise.all(runsWithArgs.map(({ row, args }) =>
        serializeRunForList(row, sessionReadModel.linkedSessions(row, args)))),
      limit,
      status: status ?? null,
    });
  });

  // 実行キューの状態と同時実行上限。 上限は 0 で無制限 (キュー無効)。
  app.get("/queue", async (c) => {
    if (!deps.queue) return c.json({ error: "queue_not_configured" }, 503);
    return c.json({
      max_concurrency: deps.queue.maxConcurrency(),
      active: await deps.queue.activeCount(),
      queued: await deps.queue.queuedCount(),
    });
  });

  app.patch("/queue", async (c) => {
    if (!deps.queue || !deps.adminState) return c.json({ error: "queue_not_configured" }, 503);
    const body = await c.req.json().catch(() => null);
    const parsed = QueueSettingsSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", details: parsed.error.issues }, 400);
    await deps.adminState.setDelegationMaxConcurrency(parsed.data.max_concurrency);
    // 上限を引き上げた/外した直後に待ち行列が動くよう、 その場で払い出す。
    await deps.queue.drain();
    return c.json({
      max_concurrency: deps.queue.maxConcurrency(),
      active: await deps.queue.activeCount(),
      queued: await deps.queue.queuedCount(),
    });
  });

  app.get("/runs/:id", async (c) => {
    const row = await deps.repo.findRun(c.req.param("id"));
    if (!row) return c.json({ error: "not_found" }, 404);
    const sessions = await deps.sessions?.listDelegationSessionsForRun({
      runId: row.id,
      childSessionId: row.child_session_id,
      callName: row.call_name,
      createdAtMs: row.created_at,
    }) ?? [];
    const sessionReadModel = new DelegationRunSessionReadModel(sessions);
    const args = safeJsonParse<Record<string, unknown>>(row.args_json, {});
    return c.json({ run: await serializeRun(row, sessionReadModel.linkedSessions(row, args)) });
  });

  /**
   * 状態照会専用の読み取り口。 POST /runs/:id/status (終端報告) と分け、 照会のつもりで
   * 終端状態が書き込まれないようにする (spec/feature/delegation.md#状態照会と終端報告の分離)。
   */
  app.get("/runs/:id/status", async (c) => {
    const row = await deps.repo.findRun(c.req.param("id"));
    if (!row) return c.json({ error: "not_found" }, 404);
    return c.json(describeRunStatusForQuery(row));
  });

  app.get("/options", async (c) => {
    const provider = c.req.query("provider") ?? "";
    const model = c.req.query("model") ?? null;
    return c.json({ provider, model, suggestions: delegationOptionSuggestions(provider, model) });
  });

  // ── Mutating endpoints (bearer auth) ─────────────────────
  app.post("/templates", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = CreateTemplateSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    // 空欄許容: call_name は自動採番 (title スラッグ → ランダム)、 title 空は call_name で代替、
    // prompt_template 空はそのまま空文字で保存 (invoke 時に context だけ載る)。
    const call_name = await resolveCallName(deps.repo, parsed.data.call_name, parsed.data.title);
    const title = (parsed.data.title ?? "").trim() || call_name;
    const candidate = {
      id: "new",
      call_name,
      title,
      is_active: parsed.data.is_active === false ? 0 : 1,
      forum_tag: parsed.data.forum_tag === true ? 1 : 0,
      input_schema: parsed.data.input_schema ?? [],
    } satisfies ForumTemplateTagSource;
    const forumTagError = await validateForumTagCandidate(candidate);
    if (forumTagError) return c.json({ error: "invalid_forum_tag", detail: forumTagError }, 400);
    const row = await deps.repo.createTemplate({
      ...parsed.data,
      call_name,
      title,
      prompt_template: parsed.data.prompt_template ?? "",
    });
    invalidateTemplates("create", row);
    return c.json({ template: serializeTemplate(row) }, 201);
  });

  app.put("/templates/:identifier/overrides", async (c) => {
    const template = await deps.repo.findTemplate(c.req.param("identifier")) ?? await deps.repo.findTemplateByCallName(c.req.param("identifier"));
    if (!template) return c.json({ error: "not_found" }, 404);
    const parsed = TemplateOverrideSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten(), allowed_patch_keys: TEMPLATE_OVERRIDE_PATCH_KEYS }, 400);
    try {
      const override = await deps.repo.upsertTemplateOverride({ template_id: template.id, scope_kind: parsed.data.scope_kind, scope_key: parsed.data.scope_key, patch_json: JSON.stringify(parsed.data.patch), is_active: parsed.data.is_active });
      invalidateTemplates("patch", template);
      return c.json({ override: serializeTemplateOverride(override) });
    } catch (error) {
      return c.json({ error: "invalid_override", detail: (error as Error).message }, 400);
    }
  });

  app.delete("/templates/:identifier/overrides/:overrideId", async (c) => {
    const template = await deps.repo.findTemplate(c.req.param("identifier")) ?? await deps.repo.findTemplateByCallName(c.req.param("identifier"));
    if (!template) return c.json({ error: "not_found" }, 404);
    const target = (await deps.repo.listTemplateOverrides(template.id)).find((row) => row.id === c.req.param("overrideId"));
    if (!target) return c.json({ error: "not_found" }, 404);
    await deps.repo.deleteTemplateOverride(target.id);
    invalidateTemplates("patch", template);
    return c.json({ ok: true });
  });

  // 可搬 JSON を貼り付けて新規テンプレを作成する (コピー/貼付による複製・移植)。
  // call_name は衝突回避で自動採番 (resolveCallName) するため、 貼付で常に新規が立つ。
  app.post("/templates/import", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = parsePortable(body);
    if (!parsed.ok) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const p = parsed.data;
    const call_name = await resolveCallName(deps.repo, p.call_name, p.title);
    const title = (p.title ?? "").trim() || call_name;
    const candidate = {
      id: "new",
      call_name,
      title,
      is_active: 1,
      forum_tag: p.forum_tag === true ? 1 : 0,
      input_schema: p.input_schema ?? [],
    } satisfies ForumTemplateTagSource;
    const forumTagError = await validateForumTagCandidate(candidate);
    if (forumTagError) return c.json({ error: "invalid_forum_tag", detail: forumTagError }, 400);
    const row = await deps.repo.createTemplate({
      call_name,
      title,
      description: p.description,
      target_provider: p.target_provider,
      model: p.model ?? null,
      runtime_options: p.runtime_options,
      prompt_template: p.prompt_template ?? "",
      input_schema: p.input_schema,
      default_cwd: p.default_cwd ?? null,
      project: p.project ?? null,
      emoji: p.emoji,
      forum_tag: p.forum_tag,
      review_only: p.review_only,
      category: p.category,
      sort_order: p.sort_order,
    });
    invalidateTemplates("import", row);
    return c.json({ template: serializeTemplate(row) }, 201);
  });

  // 既存テンプレを複製して新規テンプレとして保存する (export→import のワンステップ版)。
  // call_name は元テンプレと衝突するため resolveCallName が自動で -2, -3, … を採番する。
  app.post("/templates/:id/duplicate", async (c) => {
    const id = c.req.param("id");
    const source = await deps.repo.findTemplate(id);
    if (!source) return c.json({ error: "not_found" }, 404);
    const p = templateToPortable(source);
    const call_name = await resolveCallName(deps.repo, p.call_name, p.title);
    const title = `${(p.title ?? "").trim() || call_name} copy`;
    const row = await deps.repo.createTemplate({
      call_name,
      title,
      description: p.description,
      target_provider: p.target_provider,
      model: p.model ?? null,
      runtime_options: p.runtime_options,
      prompt_template: p.prompt_template ?? "",
      input_schema: p.input_schema,
      default_cwd: p.default_cwd ?? null,
      project: p.project ?? null,
      emoji: p.emoji,
      forum_tag: false,
      review_only: p.review_only,
      category: p.category,
      sort_order: p.sort_order,
    });
    invalidateTemplates("duplicate", row);
    return c.json({ template: serializeTemplate(row) }, 201);
  });

  app.patch("/templates/:id", async (c) => {
    const id = c.req.param("id");
    const current = await deps.repo.findTemplate(id);
    if (!current) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = PatchTemplateSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const candidate = {
      id,
      call_name: current.call_name,
      title: parsed.data.title ?? current.title,
      is_active: parsed.data.is_active === undefined ? current.is_active : (parsed.data.is_active ? 1 : 0),
      forum_tag: parsed.data.forum_tag === undefined ? current.forum_tag : (parsed.data.forum_tag ? 1 : 0),
      input_schema: parsed.data.input_schema ?? current.input_schema,
    } satisfies ForumTemplateTagSource;
    const forumTagError = await validateForumTagCandidate(candidate, id);
    if (forumTagError) return c.json({ error: "invalid_forum_tag", detail: forumTagError }, 400);
    let row: Awaited<ReturnType<DelegationRepo["updateTemplate"]>>;
    try {
      row = await deps.repo.updateTemplate(id, parsed.data);
      if (parsed.data.model !== undefined) await deps.repo.pinTemplateModel(id);
    } catch (error) {
      if ((error as Error).message === REVIEW_ONLY_UNFINISHED_RUN_ERROR) {
        return c.json({ error: REVIEW_ONLY_UNFINISHED_RUN_ERROR }, 409);
      }
      throw error;
    }
    invalidateTemplates("patch", row);
    return c.json({ template: serializeTemplate(row) });
  });

  app.delete("/templates/:id", async (c) => {
    const id = c.req.param("id");
    const row = await deps.repo.findTemplate(id);
    const ok = await deps.repo.deactivateTemplate(id);
    if (!ok) return c.json({ error: "not_found" }, 404);
    invalidateTemplates("delete", row);
    return c.json({ ok: true });
  });

  app.post("/forum-tags/sync", async (c) => {
    if (!deps.syncForumTags) return c.json({ error: "discord_forum_sync_unavailable" }, 503);
    try {
      const result = await deps.syncForumTags(await deps.repo.listTemplates({ includeInactive: true }));
      return c.json({ ok: true, ...result });
    } catch (error) {
      return c.json({ error: "discord_forum_sync_failed", detail: (error as Error).message }, 400);
    }
  });

  /** 起動の途中にある Tendentia の run。 */
  const tendentiaStarting = new Set<string>();
  app.post("/invoke", async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = InvokeSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    // Tendentia の印が付いた要求は、ここで確かめて専用の狭い形だけを受ける (tendentia-grok-delegation.md)。
    const tendentia = readTendentiaInvoke(c, body, parsed.data, deps);
    if (tendentia.kind === "refused") return c.json({ error: tendentia.error }, tendentia.status);
    if (tendentia.kind === "accepted") {
      const { input } = tendentia;
      const existing = await deps.repo.findRun(input.reserved_run_id);
      if (existing && existing.call_name !== input.call_name) return c.json({ error: "request_key_in_use" }, 409);
      // 送り直しは、今の状態の照会を兼ねる。 起こせなかった run も、もう動かないので終わりとして返す。
      if (existing) {
        const ended = existing.status === "spawn_failed" ? { terminal: true, correctable: false } : {};
        return c.json({ ok: true, reused: true, run: await serializeRun(existing), ...describeRunStatusForQuery(existing), ...ended });
      }
      // run の行は起動の後にできるので、同じキーの要求が同時に来ても 1 つだけを起こす。
      if (tendentiaStarting.has(input.reserved_run_id)) return c.json({ error: "request_in_progress" }, 409);
      tendentiaStarting.add(input.reserved_run_id);
      const started = await deps.service.invoke(input).finally(() => tendentiaStarting.delete(input.reserved_run_id));
      if (!started.ok) return c.json({ error: started.error, detail: started.details }, started.error.startsWith("unknown call_name") ? 404 : 400);
      emitDelegationRunChanged(started.run);
      return c.json(await serializeInvokeResult(started));
    }
    const referenced = mergeTaskflowReference(parsed.data.args, parsed.data.taskflow_reference);
    if (!referenced.ok) return c.json({ error: referenced.error }, 400);
    parsed.data.args = referenced.args;
    // 同一キーの invoke は既存の run を返す (spec/delegation.md の request_key)。 呼び出し元は run id を持たない。
    const keyedRunId = parsed.data.request_key ? requestKeyRunId(parsed.data.request_key) : null;
    if (keyedRunId) {
      const existingRun = await deps.repo.findRun(keyedRunId);
      if (existingRun) return c.json({ ok: true, reused: true, run: await serializeRun(existingRun), ...describeRunStatusForQuery(existingRun) });
    }
    const parentSessionId = resolveParentSessionId(c.req, parsed.data.parent_session_id);
    const residentParent = parentSessionId ? await deps.sessions?.findSession(parentSessionId) : null;
    const enforceSecret = deps.enforceSessionSecret?.() ?? false;
    const parentSecretVerified = residentParent
      ? verifySessionSecret(c.req.header(SESSION_SECRET_HEADER), residentParent.metadata)
      : false;
    // 起点 (personal-contract-auto-stop.md)。持ち主本人のセッションからの委託は個人の依頼として self。
    const launchOrigin = resolveDelegationOrigin({
      requestOrigin: requestLaunchOrigin(c, body as Record<string, unknown> | null, {
        adminActorToken: deps.adminActorToken ?? null,
        internalActorToken: deps.internalActorToken ?? null,
        inputAuthority: deps.inputAuthority,
      }).origin,
      subsidiaryId: parsed.data.subsidiary_id,
      parentMetadata: residentParent ? residentParent.metadata ?? null : undefined,
      enforceSessionSecret: enforceSecret,
      parentSecretVerified,
    });
    const isResident = residentParent && isSidecarParentMetadata(residentParent.metadata);
    if (keyedRunId && isResident) return c.json({ error: "request_key_not_supported_for_sidecar" }, 400);
    if (isResident && deps.residents) {
      const packet = parseSidecarPacket(parsed.data.args.sidecar_packet);
      if (!packet.ok) return c.json({ error:"sidecar_packet_invalid",issues:packet.issues },400);
      const organization = readSubsidiaryId(residentParent.metadata) ?? "";
      if ((parsed.data.subsidiary_id ?? "") !== organization) return c.json({ error:"resident_organization_mismatch" },409);
      await reconcileResidentSidecars(deps.residents);
      const previous = await deps.residents.residents.receipt(residentParent.id,sidecarRequestKey(packet.packet));
      if (previous) return c.json({ ok:true,resident:true,receipt:previous,run:await deps.repo.findRun(previous.run_id) },202);
    }
    if (deps.sidecar) {
      // Astra With Sidecar の親は、親の contract (model/effort/branch) を子へ持ち込まず、
      // profile と委任パケットで起動入力を固定する。 通常の親はこの分岐を通らない。
      const existingResident = isResident ? await deps.residents?.residents.findByParent(residentParent.id) : null;
      const guardPorts = existingResident ? { ...deps.sidecar,
        resolveChildSpec:async () => ({ ...((await deps.sidecar?.resolveChildSpec?.()) ?? ASTRA_WITH_SIDECAR_PROFILE.child),model:existingResident.model }),
        findTemplateByCallName:async (callName:string) => {
          const template = await deps.sidecar!.findTemplateByCallName(callName);
          return template ? {...template,model:existingResident.model} : null;
        } } : deps.sidecar;
      const guarded = await guardSidecarInvoke(guardPorts, {
        call_name: parsed.data.call_name,
        args: parsed.data.args,
        parent_session_id: parentSessionId,
        overrides: parsed.data.overrides,
        triggered_by: parsed.data.triggered_by,
        subsidiary_id: parsed.data.subsidiary_id ?? null,
        project: parsed.data.project ?? null,
      });
      if (guarded.kind === "reject") {
        return c.json({
          error: guarded.code,
          detail: guarded.detail,
          ...(guarded.issues ? { issues: guarded.issues } : {}),
          ...(guarded.blocking_run_ids ? { blocking_run_ids: guarded.blocking_run_ids } : {}),
        }, guarded.status);
      }
      if (guarded.kind === "allow") {
        if (existingResident && deps.residents) {
          try {
            const receipt = await continueResidentSidecar(deps.residents,{ parentId:residentParent!.id,
              packet:guarded.packet,organization:readSubsidiaryId(residentParent!.metadata) ?? "",invocation:guarded.input });
            if (receipt) {
              recordSidecarLaunch(deps.sidecar,{parentSessionId:residentParent!.id,requestKey:guarded.requestKey,runId:receipt.run_id,error:null});
              emitDelegationRunChanged(await deps.repo.findRun(receipt.run_id));
              return c.json({ok:true,resident:true,receipt,run:await deps.repo.findRun(receipt.run_id)},202);
            }
          } catch (error) { return c.json({error:error instanceof Error ? error.message : "resident_followup_failed"},409); }
        }
        let reserved: Awaited<ReturnType<typeof prepareResidentChild>> | null = null;
        if (isResident && deps.residents) {
          try { reserved = await prepareResidentChild(deps.residents,{ parentId:residentParent.id,packet:guarded.packet,
            organization:readSubsidiaryId(residentParent.metadata) ?? "",model:guarded.input.overrides!.model! }); }
          catch (error) { return c.json({ error:error instanceof Error ? error.message : "resident_reservation_failed" },409); }
        }
        const sidecarResult = await deps.service.invoke({ ...guarded.input, origin: launchOrigin,
          ...(reserved ? { reserved_run_id:reserved.receipt.run_id,
            extra_prompt:`Resident child generation ${reserved.child.generation}: report this run, then remain available; do not end the session after reporting.` } : {}) });
        recordSidecarLaunch(deps.sidecar, {
          parentSessionId: parentSessionId!,
          requestKey: guarded.requestKey,
          runId: sidecarResult.ok ? sidecarResult.run.id : null,
          error: sidecarResult.ok ? null : sidecarResult.error,
        });
        if (!sidecarResult.ok) {
          // Service errors before launch are definitive; a returned run may carry
          // an uncertain spawn outcome and remains reserved for reconciliation.
          if (reserved && deps.residents && !await deps.repo.findRun(reserved.receipt.run_id))
          {
            await deps.residents.residents.close(reserved.child.id,reserved.child.generation,true,`validation_failed:${sidecarResult.error}`);
            await deps.residents.residents.failRequest(reserved.receipt.parent_id,reserved.receipt.request_key,sidecarResult.error);
          }
          return c.json({ error: sidecarResult.error, detail: sidecarResult.details }, 400);
        }
        if (reserved && deps.residents) await reconcileResidentSidecars(deps.residents);
        emitDelegationRunChanged(sidecarResult.run);
        return c.json({
          ...await serializeInvokeResult(sidecarResult),
          sidecar: { request_key: guarded.requestKey, attempt: guarded.attempt },
        });
      }
    }
    const parentSession = parentSessionId && deps.sessions ? await deps.sessions.findSession(parentSessionId) : null;
    // 呼び出し側が親の作業リポ外の cwd を明示した委託には、 親の作業契約を持ち込まない (Actio 442bd0cc)。
    const contract = parentSession && contractAppliesToDelegation(parentSession.repo_path, parsed.data.cwd)
      ? parseContractMetadata(parentSession.metadata ?? null) : null;
    // 呼び出し側の明示 (cwd / branch / worktree) は契約に勝ち、 契約は未指定だけを埋める (Actio 31556a85)。
    const workTarget = resolveDelegationWorkTarget({
      explicit: { cwd: parsed.data.cwd, branch: parsed.data.branch, worktree: parsed.data.worktree },
      contract: contract ? { work_location: contract.work_location?.value, work_branch: contract.work_branch?.value } : null,
      parentRepoPath: parentSession?.repo_path,
    });
    const result = await deps.service.invoke({
      model_tier: parsed.data.model_tier,
      call_name: parsed.data.call_name,
      args: parsed.data.args,
      cwd: workTarget.cwd,
      contract_branch: workTarget.contractBranch,
      branch: workTarget.branch,
      worktree: workTarget.worktree,
      extra_prompt: parsed.data.extra_prompt,
      memory_links: parsed.data.memory_links,
      triggered_by: parsed.data.triggered_by,
      origin: launchOrigin,
      spawn: parsed.data.spawn,
      options: parsed.data.options,
      overrides: parsed.data.overrides,
      ...(contract ? { parent_model_contract: {
        provider: parentSession?.provider ?? null,
        terms: { model: contract.model, effort: contract.effort },
      } } : {}),
      parent_session_id: parentSessionId,
      subsidiary_id: parsed.data.subsidiary_id ?? null,
      actio_team_id: parsed.data.actio_team_id ?? null,
      department_id: parsed.data.department ?? null,
      project: parsed.data.project ?? null,
      requester_discord_user_id: parsed.data.requester_discord_user_id ?? null,
      source_discord_guild_id: parsed.data.source_discord_guild_id ?? null,
      source_discord_channel_id: parsed.data.source_discord_channel_id ?? null,
      ...(keyedRunId ? { reserved_run_id: keyedRunId } : {}),
    });
    if (!result.ok) {
      const status = result.error.startsWith("unknown call_name") ? 404 : 400;
      return c.json({ error: result.error, detail: result.details }, status);
    }
    emitDelegationRunChanged(result.run);
    return c.json(await serializeInvokeResult(result));
  });

  async function serializeInvokeResult(result: Extract<Awaited<ReturnType<DelegationService["invoke"]>>, { ok: true }>) {
    return {
      ok: true,
      run: await serializeRun(result.run),
      rendered_prompt: result.rendered_prompt,
      prompt_file_path: result.prompt_file_path,
      spawn_pid: result.spawn_pid,
      spawn_command: result.spawn_command,
      spawn_cwd: result.spawn_cwd,
      spawn_branch: result.spawn_branch,
      spawn_branch_source: delegationBranchSource(result.spawn_branch, result.run.id),
      spawn_worktree_path: result.spawn_worktree_path,
      spawn_worktree_created: result.spawn_worktree_created,
      spawn_worktree_state: result.spawn_worktree_state,
    };
  }

  /**
   * 終了済み run に残ったプロセス (ゾンビ委託) を今すぐ走査する。
   *
   * `?reap=1` を付けたときだけ停止する。 既定は検出のみで、 kill は明示操作。
   * 定期走査は bootstrap の startFinishedRunReaper 側。
   */
  app.post("/finished-run-scan", async (c) => {
    if (!deps.sessions) return c.json({ error: "sessions repo not available" }, 503);
    const reap = ["1", "true", "yes"].includes((c.req.query("reap") ?? "").toLowerCase());
    const sessions = deps.sessions;
    const graceSec = deps.adminState?.getDelegationFinishedRunGraceSec?.();
    const zombies = await scanFinishedRuns({
      runs: deps.repo,
      sessions: { findSession: async (id) => await sessions.findSession(id) },
      resolveEnabled: () => true,
      resolveAutoReap: () => reap,
      resolveGraceMs: graceSec === undefined ? undefined : () => graceSec * 1000,
    });
    return c.json({ ok: true, reaped: reap, count: zombies.length, zombies });
  });

  app.post("/runs/:id/status", async (c) => {
    const id = c.req.param("id");
    const row = await deps.repo.findRun(id);
    if (!row) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = StatusSchema.safeParse(body);
    if (!parsed.success) {
      return c.json({ error: "invalid_body", detail: parsed.error.flatten(), query_hint: `状態の確認は GET /v1/delegation/runs/${id}/status を使う` }, 400);
    }
    const resident = row.parent_session_id ? await deps.residents?.residents.findByParent(row.parent_session_id) : null;
    if (resident && resident.current_run_id === row.id
      && parsed.data.resident_generation !== undefined && parsed.data.resident_generation !== resident.generation) {
      return c.json({error:"resident_generation_mismatch"},409);
    }
    const status = normalizeDelegationStatus(parsed.data.status);
    if (!status) return c.json({ error: "invalid_status" }, 400);
    const parentMetadata = row.parent_session_id ? (await deps.sidecar?.findSession(row.parent_session_id))?.metadata ?? null : null;
    if (status !== "running" && isSidecarParentMetadata(parentMetadata)) {
      // 親が差分と証拠で採否を決められるよう、返却項目の欠けと失敗の種類を通知へ載せる。
      const review = reviewSidecarReturn(status, parsed.data.sidecar_return);
      parsed.data.detail = [parsed.data.detail?.trim(), ...review.lines].filter(Boolean).join("\n").slice(0, 4000);
    }
    if (row.status === "completed" || row.status === "failed") {
      // 終端状態は訂正できない。 再送が無視されたことを応答で明示する。
      return c.json({ ok: true, run: await serializeRun(row), requeued_run: null, duplicate: true, terminal: true, correctable: false });
    }
    // 化けた本文は復元できない。 残作業は spec/tasks の md → Memoria タスクへ永続化
    // されるので、 台帳に入る前にここで落として送り直させる (report-encoding.ts)。
    const garbledFields = findGarbledReportFields(parsed.data);
    if (garbledFields.length > 0) {
      statusLogger.warn({ run_id: id, fields: garbledFields }, "delegation status report is garbled; rejected");
      return c.json({ error: "garbled_report", fields: garbledFields, detail: GARBLED_REPORT_HINT }, 400);
    }
    const recordEvidence = async (evidence: CompletionEvidenceVerdict) => {
      for (const sessionId of new Set([row.child_session_id, row.parent_session_id].filter((value): value is string => !!value))) {
        await deps.sessions?.appendEvent({ session_id: sessionId, ts: nowSec(), kind: "completion.evidence",
          payload: { run_id: row.id, ok: evidence.ok, checked: evidence.ok ? evidence.checked : true,
            acceptance: evidence.ok ? evidence.acceptance ?? "not_checked" : "rejected", reason: evidence.ok ? null : evidence.reason } });
        eventBus.emit({ type: "session.event", session_id: sessionId, kind: "completion.evidence", ts: nowSec() });
      }
    };
    // completed は全委託で証跡検査に通す。 category / review_only が変えるのは「何を証跡に
    // するか」だけ。 テンプレを後から編集・削除しても判定が動かないよう、 category は起動時
    // snapshot を使う。 テンプレが消えている run は review_only を確認できないため、
    // branch 証跡を要求する側へ倒す。
    const reviewOnly = status === "completed" && row.template_id !== null
      && (await deps.repo.findTemplate(row.template_id))?.review_only === 1;
    const evidencePolicy = status === "completed" ? resolveCompletionEvidencePolicy({ category: row.category, reviewOnly }) : null;
    let acceptanceItems: readonly AugurAcceptanceItem[] = [];
    if (evidencePolicy && !evidencePolicy.branchRequired) {
      // パートタイマーとレビュー専用テンプレは成果が branch ではない。 成果の記述が無い
      // completed は本文未確認の報告と区別できないので拒否するが、 新しい検査なので
      // run は書き換えず再送できる形で返す。
      const evidence = await verifyBranchExemptCompletion(row, parsed.data, {
        acceptanceReport: parsed.data.acceptance_report ?? null,
        workspaceRoots: deps.workspaceRoots?.() ?? [],
      });
      await recordEvidence(evidence);
      if (!evidence.ok) return c.json({ error: "completed_without_evidence", reason: evidence.reason, retryable: true }, 409);
      if (evidence.checked) acceptanceItems = evidence.acceptanceItems ?? [];
    }
    if (evidencePolicy?.branchRequired) {
      // 契約書式の受け入れ条件を置いた委託は、 自己申告 `met` を Augur の集計と突合する
      // (spec/feature/task-workflow.md §5)。 契約ファイルが無い run は従来どおり branch 証跡のみ。
      const evidence = await verifyCompletionEvidence(row, {
        acceptanceReport: parsed.data.acceptance_report ?? null,
        workspaceRoots: deps.workspaceRoots?.() ?? [],
      });
      await recordEvidence(evidence);
      // 共有 checkout (workspace root / 再利用した main) で起動した run は、 別リポの
      // worktree と PR で成果を出すので起動 checkout に branch 証跡が残らない。 その場合は
      // この run の子セッションが提出してマージされた PR を証跡にする (Actio f096debe / 0a1f4613)。
      const hasMergedChildPr = !evidence.ok
        && MERGED_PR_SUBSTITUTABLE_REASONS.has(evidence.reason)
        && row.child_session_id !== null
        && (await deps.prs?.list({
          author_session_id: row.child_session_id,
          states: ["merged"],
          limit: 1,
        }))?.length === 1;
      if (!evidence.ok && !hasMergedChildPr) {
        const error = `completed rejected: no completion evidence (${evidence.reason})`;
        const rejected = (await deps.repo.updateRunStatus(id, "failed", error))!;
        emitDelegationRunChanged(rejected);
        deps.service.recordEffortOutcome(rejected, "failed");
        void sweepCommitRequest(rejected, deps);
        if (rejected.parent_session_id) {
          const text = buildDelegationStatusNotification(rejected, { ...parsed.data, status: "failed", detail: error });
          const ts = nowSec();
          const source = `delegation:${rejected.id}:status`;
          await deps.sessions?.appendEvent({ session_id: rejected.parent_session_id, ts, kind: "inject", payload: { text, source } });
          eventBus.emit({ type: "session.inject", target_session_id: rejected.parent_session_id, text, source, ts });
          eventBus.emit({ type: "delegation.mirror", target_session_id: rejected.parent_session_id, run_id: rejected.id, child_session_id: rejected.child_session_id, text, ts });
        }
        void deps.queue?.drain();
        return c.json({ error: "completed_without_evidence" }, 409);
      }
      if (evidence.ok && evidence.checked) acceptanceItems = evidence.acceptanceItems ?? [];
    }
    const unmet = planUnmetAcceptance(status === "completed" ? parsed.data.acceptance_report ?? [] : [], acceptanceItems);
    let verificationReference: string | null = null;
    if (unmet.waiting.length > 0) {
      const repoPath = row.spawn_worktree_path ?? row.spawn_cwd;
      if (!repoPath || !deps.taskStore?.create) return c.json({ error: "verification_wait_unavailable" }, 503);
      try {
        const task = await deps.taskStore.create({
          repoPath, subsidiaryId: row.subsidiary_id ?? null, issuedBySessionId: row.child_session_id,
          sourceRef: `acceptance-verification:${row.id}`, title: `受入条件の検証待ち (${row.id})`,
          kind: "検証待ち", memoryLinks: [], status: "blocked",
          body: [`委託 run ${row.id}`, "未確認の条件と報告時の注記", "",
            ...unmet.waiting.map(item => `- ${item.criterion}${item.note ? `\n  ${item.note}` : ""}`)].join("\n"),
        });
        verificationReference = task.path;
      } catch {
        statusLogger.warn({ run_id: row.id, count: unmet.waiting.length }, "acceptance verification task write unconfirmed");
        return c.json({ error: "verification_wait_write_unconfirmed", count: unmet.waiting.length }, 503);
      }
      const current = await deps.repo.findRun(id);
      if (current?.status === "completed" || current?.status === "failed") {
        return c.json({ ok: true, run: await serializeRun(current), requeued_run: null, duplicate: true, terminal: true, correctable: false });
      }
    }
    const effectiveRemaining = unmet.work.length + unmet.waiting.length > 0
      ? unmet.work.map((item) => ({ title: `未達受け入れ条件: ${item.criterion}`, note: item.note ?? undefined }))
      : parsed.data.remaining ?? [];
    const workRemaining = effectiveRemaining.filter((item) => !isWaitRemaining(item));
    const isPartial = workRemaining.length > 0;
    const waitOnlyPartial = isWaitOnlyPartial({
      status, remainingCount: effectiveRemaining.length, workRemainingCount: workRemaining.length,
    });
    const residentMarker = readResidentMarker(row.child_session_id ? (await deps.sessions?.findSession(row.child_session_id))?.metadata ?? null : null);
    const continuation = isPartial ? (residentMarker ? "in-session" : await readRunContinuation(deps.sessions, row.child_session_id)) : "requeue";
    let requeuedRun = null;
    let partialRequeueClaimed = false;
    let partialFailureError: string | null = null;
    let remainingReferences: string[] = [];
    if (isPartial) {
      if (continuation === "requeue") {
        const depth = await requeueDepth(row, deps.repo);
        if (depth >= partialRequeueMaxDepth()) {
          partialFailureError = `partial_requeue_limit: depth=${depth} remaining_count=${workRemaining.length}`;
        } else {
          const claimed = await deps.repo.claimPartialRequeue(id);
          if (!claimed) {
            const current = await deps.repo.findRun(id);
            if (current?.status === "completed" || current?.status === "failed") {
              return c.json({ ok: true, run: await serializeRun(current), requeued_run: null, duplicate: true });
            }
            if (current?.status === "blocked" && current.error === PARTIAL_REQUEUE_CLAIM_ERROR) {
              return c.json({ error: PARTIAL_REQUEUE_CLAIM_ERROR }, 409);
            }
            return c.json({ error: "run_not_reportable", status: current?.status ?? null }, 409);
          }
          partialRequeueClaimed = true;
        }
      }
      try {
        if (!partialFailureError && deps.taskStore && workRemaining.length > 0) {
          const repoPath = row.spawn_worktree_path ?? row.spawn_cwd;
          if (!repoPath) {
            if (partialRequeueClaimed) await deps.repo.releasePartialRequeueClaim(id, row.status, row.error);
            return c.json({ error: "partial_task_repo_unknown" }, 409);
          }
          const written = await deps.taskStore.writeRemainingTasks({
            issuedBySessionId: row.child_session_id ?? null,
            repoPath,
            sourceRunId: await rootRunId(row, deps.repo),
            project: row.call_name,
            subsidiaryId: row.subsidiary_id,
            remaining: workRemaining,
          });
          remainingReferences = [...written.created, ...written.existed];
          if (written.created.length === 0 && written.existed.length > 0) partialFailureError = "partial_no_progress";
        }
        if (!partialFailureError && continuation === "requeue") {
          const answeredQuestions = deps.answeredQuestions;
          const resolvedAnswers = answeredQuestions
            ? await continuationAnswerContext(row, {
                findRun: (runId) => deps.repo.findRun(runId),
                listAnsweredBySession: (sessionId, limit) => answeredQuestions.listAnsweredBySession(sessionId, limit),
              })
            : undefined;
          const requeued = await requeuePartialRun({ run: row, remaining: workRemaining, references: remainingReferences, service: deps.service, resolvedAnswers });
          if (!requeued.ok) {
            await deps.repo.releasePartialRequeueClaim(id, row.status, row.error);
            return c.json({ error: "partial_requeue_failed", detail: requeued.error }, 500);
          }
          requeuedRun = requeued.run;
          emitDelegationRunChanged(requeued.run);
        } else if (!partialFailureError && row.child_session_id) {
          const text = `残作業を Actio から取得して同一セッションで継続してください。\n${remainingReferences.join("\n")}`;
          const ts = nowSec();
          const source = `delegation:${row.id}:continue`;
          await deps.sessions?.appendEvent({
            session_id: row.child_session_id,
            ts,
            kind: "inject",
            payload: { text, source },
          });
          eventBus.emit({ type: "session.inject", target_session_id: row.child_session_id, text, source, ts });
        }
      } catch (error) {
        if (partialRequeueClaimed) await deps.repo.releasePartialRequeueClaim(id, row.status, row.error);
        throw error;
      }
    }
    const verificationOnly = verificationReference !== null && !isPartial;
    const verificationReason = verificationReference ? `受入条件の検証待ち (${unmet.waiting.length} 件) ${verificationReference}` : null;
    const persistedStatus: "running" | "completed" | "failed" = partialFailureError || verificationOnly
      ? "failed"
      : isPartial
      ? (continuation === "in-session" ? "running" : "completed")
      : status === "partial" ? "completed" : status;
    const updated = (await deps.repo.updateRunStatus(
      id,
      persistedStatus,
      persistedStatus === "failed" ? (partialFailureError ?? verificationReason ?? parsed.data.detail ?? parsed.data.result ?? row.error) : row.error,
    ))!;
    emitDelegationRunChanged(updated);
    if (deps.residents) await reconcileResidentSidecars(deps.residents);
    if ((!isPartial || partialFailureError) && (persistedStatus === "completed" || persistedStatus === "failed")) {
      deps.service.recordEffortOutcome(updated, persistedStatus);
      void deps.service.recordTaskRunEnd?.(updated, persistedStatus);
      // 終了時に依頼ファイルを掃き出す。 サンドボックス下の委託先は `.git` に書けないので、
      // 「実装は済んだがコミットできないまま failed」 を最後に拾う経路がここ。
      void sweepCommitRequest(updated, deps);
    }
    if ((status === "completed" || status === "partial" || status === "failed") && updated.parent_session_id) {
      const text = buildDelegationStatusNotification(updated, {
        ...parsed.data,
        ...(verificationReason ? { detail: [verificationReason, parsed.data.detail].filter(Boolean).join("\n").slice(0, 4000) } : {}),
        status: notifiedStatus({ partialFailure: !!partialFailureError, workPartial: isPartial, waitOnlyPartial: waitOnlyPartial || verificationOnly, persisted: persistedStatus }),
      }, waitOnlyPartial || verificationOnly
        ? { kind: "wait-only" }
        : isPartial
          ? (continuation === "in-session" ? { kind: "in-session" } : { kind: "requeued", runId: requeuedRun?.id ?? null })
          : undefined);
      await deps.sessions?.appendEvent({
        session_id: updated.parent_session_id,
        ts: nowSec(),
        kind: "inject",
        payload: { text, source: `delegation:${updated.id}:status` },
      });
      eventBus.emit({
        type: "session.inject",
        target_session_id: updated.parent_session_id,
        text,
        source: `delegation:${updated.id}:status`,
        ts: nowSec(),
      });
      eventBus.emit({
        type: "delegation.mirror",
        target_session_id: updated.parent_session_id,
        run_id: updated.id,
        child_session_id: updated.child_session_id,
        text,
        ts: nowSec(),
      });
    }
    // 終了報告でスロットが 1 つ空く → 待たせている run を即起動する (定期 drain を待たない)。
    if (updated.status === "completed" || updated.status === "failed") {
      void deps.queue?.drain();
    }
    const finishedWork = updated.status === "completed" && !isPartial && !waitOnlyPartial && !residentMarker;
    const sessions = deps.sessions;
    const taskStore = deps.taskStore;
    if (finishedWork && sessions && taskStore) {
      // 状態はもう記録済み。後続処理の失敗を 500 にしない (status-followups.ts)。
      await runAfterRecorded(updated.id, "decomposition check", () => injectDecompositionWhenMissing({
        run: updated, sessions, store: taskStore, hasPendingQuestion: deps.hasPendingQuestion,
      }));
    }
    if (finishedWork) void deps.onTaskflowCompleted?.(updated);
    return c.json({ ok: true, run: await serializeRun(updated), requeued_run: requeuedRun ? await serializeRun(requeuedRun) : null,
      ...(verificationReference ? { verification_wait: verificationReference } : {}) });
  });

  // 委託先の代わりにコミットする。 Codex は sandbox_mode=workspace-write で走るため
  // `.git` に書けず (index.lock が Permission denied)、 実装が済んでいてもコミットできない。
  // run が所有する worktree / ブランチに限定して Concordia が代行する。
  app.post("/runs/:id/commit", async (c) => {
    const id = c.req.param("id");
    const row = await deps.repo.findRun(id);
    if (!row) return c.json({ error: "not_found" }, 404);

    const body = await c.req.json().catch(() => null);
    const parsed = RunCommitSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const request = parseCommitRequest(parsed.data);
    // zod を通っても paths の規則 (絶対パス / 親参照 / pathspec magic) で落ちうる。
    // 理由を返さないと委託先は直しようがない。
    if (!request) return c.json({ error: "invalid_request", detail: COMMIT_REQUEST_SHAPE_HINT }, 400);

    const outcome = await commitForRun(row, request);
    if (!outcome.ok) {
      // guard 拒否は依頼側の状態の問題 (409)、 git 自体の失敗は Concordia 側の
      // 失敗なので 500。 同じ 409 に混ぜると呼び出し側が再試行可否を判断できない。
      return c.json({ error: outcome.code, detail: outcome.detail }, outcome.code === "git_failed" ? 500 : 409);
    }
    return c.json({ ok: true, sha: outcome.sha, files: outcome.files });
  });

  /**
   * 子セッションが inject を受け取れる状態か。 eventBus 経由の session.inject は /ws に
   * 接続中の WS client (Lictor 側の pty 書き込み口) にしか届かない (api/ws.ts の
   * target_session_id フィルタ)。 session 行は在っても ws_clients===0 (再接続待ち/未接続)
   * の間は書き込み先が無く inject が静かに消えるため、 無条件に ok:true を返さない
   * (設定不備/未接続の無言フォールバック禁止 — coding-conventions §6)。
   */
  async function checkChildInjectable(
    row: DelegationRunRow,
  ): Promise<{ ok: true; childSessionId: string } | { ok: false; status: 404 | 409; error: string; detail?: string }> {
    if (!row.child_session_id) return { ok: false, status: 409, error: "child_session_not_claimed" };
    if (deps.sessions) {
      const childSession = await deps.sessions.findSession(row.child_session_id);
      if (!childSession) return { ok: false, status: 404, error: "child_session_not_found" };
      if (childSession.ws_clients <= 0) {
        return {
          ok: false,
          status: 409,
          error: "child_session_not_connected",
          detail: "no live pty/ws client is attached to this session; inject would be silently dropped",
        };
      }
    }
    return { ok: true, childSessionId: row.child_session_id };
  }

  /** 子セッションへ 1 通 inject し、 親セッションへ写す (parent / followup 共通)。 */
  async function injectToChild(row: DelegationRunRow, childSessionId: string, rawText: string, source: string): Promise<number> {
    const text = buildDelegationInjectText({ runId: row.id, text: rawText });
    const ts = nowSec();
    await deps.sessions?.appendEvent({
      session_id: childSessionId,
      ts,
      kind: "inject",
      payload: { text, source: `delegation:${row.id}:${source}` },
    });
    eventBus.emit({
      type: "session.inject",
      target_session_id: childSessionId,
      text,
      source: `delegation:${row.id}:${source}`,
      ts,
    });
    if (row.parent_session_id) {
      eventBus.emit({
        type: "delegation.mirror",
        target_session_id: row.parent_session_id,
        run_id: row.id,
        child_session_id: childSessionId,
        text,
        ts,
      });
    }
    return ts;
  }

  app.post("/runs/:id/inject", async (c) => {
    const id = c.req.param("id");
    const row = await deps.repo.findRun(id);
    if (!row) return c.json({ error: "not_found" }, 404);
    const target = await checkChildInjectable(row);
    if (!target.ok) return c.json({ error: target.error, detail: target.detail }, target.status);
    const body = await c.req.json().catch(() => null);
    const parsed = RunInjectSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const ts = await injectToChild(row, target.childSessionId, parsed.data.text, "parent");
    return c.json({ ok: true, target_session_id: target.childSessionId, ts });
  });

  return app;
}

function serializeLinkedSession(s: SessionRow) {
  return {
    id: s.id,
    provider: s.provider,
    repo_path: s.repo_path,
    repo_origin: s.repo_origin,
    branch: s.branch,
    host: s.host,
    started_at: s.started_at,
    ended_at: s.ended_at,
    status: s.status,
    last_seen_at: s.last_seen_at,
    current_task: s.current_task,
    metadata: s.metadata ? stripSecretSessionMetadata(safeJsonParse<Record<string, unknown> | null>(s.metadata, null)) : null,
  };
}

function stringValue(value: unknown): string | null {
  return typeof value === "string" && value.trim() ? value.trim() : null;
}

function safeJsonParse<T>(s: string, fallback: T): T {
  try { return JSON.parse(s) as T; } catch { return fallback; }
}

function resolveParentSessionId(req: { header: (name: string) => string | undefined }, bodyValue: string | undefined): string | null {
  const candidates = [
    bodyValue,
    req.header("x-concordia-parent-session-id"),
    req.header("x-concordia-session-id"),
  ];
  for (const v of candidates) {
    const s = (v ?? "").trim();
    if (s) return s;
  }
  return null;
}

function nowSec(): number {
  return Math.floor(Date.now() / 1000);
}

async function readRunContinuation(sessions: SessionsRepo | undefined, childSessionId: string | null): Promise<"requeue" | "in-session"> {
  if (!sessions || !childSessionId) return "requeue";
  const contract = parseContractMetadata((await sessions.findSession(childSessionId))?.metadata ?? null);
  return contract?.continuation?.value === "in-session" ? "in-session" : "requeue";
}

/**
 * run 終了時に `.concordia-commit.json` を拾ってコミットする。
 *
 * 委託元セッションに結果を返すのが目的の半分: 「コミットされたのか、 されなかったのか」 が
 * 分からないと、 委託元は毎回 worktree を見に行くことになる。
 */
async function sweepCommitRequest(run: DelegationRunRow, deps: DelegationApiDeps): Promise<void> {
  // sweep 全体が best-effort。 呼び出し側は `void` で投げっぱなしにするので、
  // ここで漏らした例外は unhandled rejection になる (通知側で throw しても同じ)。
  try {
    const outcome = await commitFromRequestFile(run);
    if (!outcome) return; // 依頼なし = 正常系
    const text = outcome.ok
      ? `[delegation ${run.id}] コミット代行: ${outcome.sha.slice(0, 8)} (${outcome.files} files)`
      : `[delegation ${run.id}] コミット代行に失敗: ${outcome.code} — ${outcome.detail}`;
    commitLogger.info({ runId: run.id, outcome }, "delegation commit sweep");
    if (!run.parent_session_id) return;
    await deps.sessions?.appendEvent({
      session_id: run.parent_session_id,
      ts: nowSec(),
      kind: "inject",
      payload: { text, source: `delegation:${run.id}:commit` },
    });
    eventBus.emit({
      type: "session.inject",
      target_session_id: run.parent_session_id,
      text,
      source: `delegation:${run.id}:commit`,
      ts: nowSec(),
    });
  } catch (error) {
    commitLogger.warn({ runId: run.id, err: error }, "delegation commit sweep failed");
  }
}
