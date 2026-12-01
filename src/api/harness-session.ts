/**
 * /v1/harness — ローカルセッションのハーネス強制ゲート API。 loopback 信頼境界 (token 不要)。
 *
 * thin hook (.claude/hooks/harness-*.mjs) がここを叩く:
 *  - POST /gate    : 操作 1 件を決定的述語で判定 → 監査記録 → verdict 返却 (deny で hook がブロック)。
 *  - POST /context : 着手前にハーネスルールを供給 (supply / inject)。
 *  - GET  /audit   : 監査ログ取得 (「強制が効いたか」の確認経路)。
 *  - GET  /health  : 起動確認 (hook の fail-closed プローブ用)。
 *
 * 子会社 gate と同じ思想だが per-action は LLM 不使用 (latency)。 設計: harness/session-gate.ts。
 */

import { Hono } from "hono";
import { z } from "zod";
import type { HarnessAuditRepo, HarnessAuditEvent, HarnessAuditDecision } from "../db/harness-audit-repo.js";
import type { HarnessRulesRepo } from "../db/harness-rules-repo.js";
import { layerSessionRules, type DepartmentRuleSource } from "../departments/rule-layers.js";
import { evaluateAction } from "../harness/session-gate.js";
import { relaxWorkspaceRootCommand, WORKSPACE_ROOT_RELAXABLE_RULES } from "../harness/reliability/workspace-root-command-relax.js";
import { projectPredicates, needsDddEvidence, DDD_INSTRUCTION, type ProjectHarnessPolicy } from "../harness/project-policy.js";
import { acceptanceRequirements, inspectCodeAcceptance } from "../harness/reliability/code-acceptance.js";
import { hasDddEvidenceAsync, resolveDddEvidenceRoot } from "../harness/ddd-evidence.js";
import { buildProcessGuidance } from "../control/process-guidance.js";
import { DEFAULT_PREDICATES, isEditTool, withMainPushAllowlist, type HarnessAction } from "../harness/predicates.js";
import { makeStrongModelImplPredicate } from "../harness/strong-model-gate.js";
import { ImplementationBindFailure } from "../implementation-tools/bind-failure.js";
import { bindFailureDenial } from "./harness-gate-bind-failure.js";
import { notifyUserDecision } from "../taskflow/notify.js";
import type { IntentHarnessRule, PromptIntentContext } from "../harness/prompt-intent.js";
import {
  HARNESS_BLACKBOX_DOMAINS,
  type HarnessBlackboxMeta,
  type HarnessBlackboxService,
} from "../harness/blackbox-engine.js";
import {
  analyzePromptWithClaudeModel,
  analyzePromptWithLocalLlm,
  heuristicPromptAnalysis,
} from "../harness/local-prompt-analyzer.js";
import { collectPromptResearch } from "../harness/prompt-research.js";
import type { RunClaudeFn } from "../rules/claude-runner.js";
import { readPushDirectoryBranches } from "../harness/push-directory-branches.js";
import { workflowGuidance } from "../harness/reliability/workflow-guidance.js";
import type { OpenBountyEventNotice } from "../shared/bounty-event-notice.js";
import type { TaskBranchService } from "../harness/reliability/task-branch-service.js";
import { describeSubmittedTask, taskStartWarning } from "../harness/reliability/task-branch-policy.js";
import { isRepoMismatchDenial } from "../control/succession/repo-agent-policy.js";
import { createChildLogger } from "../shared/logger.js";
import { vgWrite, type VgLevel } from "../shared/vestigium.js";

const hlog = createChildLogger("harness");

/**
 * ハーネスイベントを pino (dev コンソール/ファイル) と Vestigium (横断 JSONL) の両方へ出す。
 * ctx はメタデータのみ — コマンド/プロンプトの生データや秘密は入れない (Vestigium redact ルール)。
 */
function emit(level: VgLevel, msg: string, ctx: Record<string, unknown>): void {
  hlog[level](ctx, msg);
  vgWrite(level, msg, ctx);
}

const ActionSchema = z.object({
  tool: z.string().max(64),
  command: z.string().max(20000).optional(),
  filePath: z.string().max(4096).optional(),
  cwd: z.string().max(4096).optional(),
  project: z.string().max(256).optional(),
  branch: z.string().max(256).optional(),
  editedRepos: z.array(z.string().max(4096)).max(200).optional(),
  isWorktree: z.boolean().optional(),
  repoCommonRoot: z.string().max(4096).optional(),
});

const GateSchema = z.object({
  action: ActionSchema,
  session_id: z.string().max(128).optional(),
  hook: z.string().max(64).optional(),
});

const ContextSchema = z.object({
  task: z.string().max(8000).optional(),
  project: z.string().max(256).optional(),
  session_id: z.string().max(128).optional(),
});

const IntentSchema = z.object({
  prompt: z.string().min(1).max(20000),
  project: z.string().max(256).optional(),
  branch: z.string().max(256).optional(),
  session_id: z.string().max(128).optional(),
});

const BlackboxVerdictSchema = z.object({
  decision_id: z.number().int().positive(),
  verdict: z.enum(["ok", "ng"]),
});

/** per-prompt 意図判定に使う Sonnet モデル (env 上書き可)。 */
const INTENT_MODEL = process.env.CONCORDIA_HARNESS_INTENT_MODEL || "sonnet";

function promptAnalyzerMode(): string {
  return (process.env.CONCORDIA_PROMPT_ANALYZER || "local").toLowerCase();
}

function promptResearchEnabled(): boolean {
  return process.env.CONCORDIA_PROMPT_RESEARCH === "1";
}

interface HarnessSessionContext {
  projectPolicy?: ProjectHarnessPolicy;
  model?: string;
  implUnlocked?: boolean;
  isWorktree?: boolean;
  contractComplete?: boolean;
  contractScopeDirs?: string[];
  teamId?: string | null;
  /** 所属部署 (spec/feature/departments.md §6)。 ルール供給の部署層を決める。 */
  departmentId?: string | null;
  /** 部署のユースケースが read-only (spec/feature/dialogue-context.md §3)。 */
  useCaseReadOnly?: boolean;
  teamTestPolicy?: "confirm-queue" | "custos-unity";
  teamWorktreePolicy?: "allowed" | "repo-root-only";
  teamVisibility?: "public" | "private";
  readOnlyInquiry?: boolean;
  inquiryCaseId?: string;
  inquiryApiBaseUrl?: string;
  inquiryReadRoot?: string;
  inquiryAllowedRunIds?: string[];
}

export interface HarnessSessionApiDeps {
  consultationSafety?: Pick<import("../consultation/safety-service.js").ConsultationSafetyService, "check">;
  taskBranches?: TaskBranchService;
  audit: HarnessAuditRepo;
  /** 自然文ハーネスルール (Sonnet guard と共有)。 context 供給で列挙する。 */
  rules: HarnessRulesRepo;
  /**
   * per-prompt 意図判定層 (POST /intent) 用の Sonnet runner。 未注入なら /intent は無効
   * (opt-in)。 per-action 決定的ゲートは runClaude 不要で常時動く。
   */
  runClaude?: RunClaudeFn;
  /** Resident Lapilli blackbox engine for harness decisions and review ledger. */
  blackbox?: HarnessBlackboxService;
  /**
   * session の作業対象スコープを解決する (outside-scope 述語用)。 明示 `target_project` →
   * 無ければ登録時 `repo_path` の順で返す。 未注入 / 不明なら null (= スコープ強制なし)。
   * gate ハンドラがこれを {@link HarnessAction.targetProject} に注入する。
   */
  sessionScope?: (sessionId: string) => string | null;
  sessionContext?: (sessionId: string) => HarnessSessionContext | null;
  /** 部署の自然文ルール (rules_text) の読出し。 未注入なら部署層は harness_rules の行だけ。 */
  departmentRules?: (departmentId: string) => DepartmentRuleSource | null;
  projectPolicy?: (cwd: string) => Promise<ProjectHarnessPolicy>;
  strongImplModels?: () => string[];
  /**
   * main 直 push を許可するリポ (ディレクトリ名 or 絶対パス)。 未注入なら例外なし =
   * 従来どおり全リポで no-main-push が deny する。
   */
  mainPushAllowlist?: () => string[];
  mentionUserId?: () => string | null;
  /** 開催中のバウンティ企画 (bug-bounty.md §18.5)。 未注入なら企画なし。 */
  openBountyEvents?: () => OpenBountyEventNotice[];
  /**
   * 月次予算の判定 (spec/feature/usage-budgets.md §5.2)。 その時点の消費を引き受ける帰属先の予算が尽きていれば deny。
   * 未注入なら判定しない。 判定の失敗はツールを止めない (集計の不調で全作業を止めない)。
   */
  budgetGate?: (sessionId: string) => Promise<{ deny: false } | { deny: true; reason: string }>;
  /**
   * リポ担当への受け渡し (spec/feature/session-auto-succession.md §3.1 02a)。 deny 後に呼び、
   * cwd と作業先のずれによる deny なら担当を準備して、 依頼文の書き方 (または既存担当の案内) を返す。
   * 未注入・対象外なら null で、 deny 応答は従来どおり。
   */
  repoAgentGuidance?: (input: RepoAgentGateInput) => string | null;
  /**
   * TB-ROOT-CMD (spec/feature/task-branch-harness.md): この root 配下のシェルコマンドは、作業境界のずれ系
   * rule の deny を warn へ下げる。未注入・空なら従来どおり。都度呼ぶ (WebUI の変更を再起動なしで反映)。
   */
  workspaceRootCommandRelaxRoots?: () => readonly string[];
  /** TB-ROOT-DRIFT: TB-ROOT-CMD で止めずに通したずれの記録先。未注入なら記録しない。 */
  recordRootCommandDrift?: (sessionId: string, input: { repo: string; branch: string | null; rules: string[] }) => void;
}

export interface RepoAgentGateInput {
  sessionId: string;
  hits: ReadonlyArray<{ rule: string; decision: string }>;
  cwd: string | null;
  filePath: string | null;
}

/**
 * cwd と作業先のずれによる deny に、 リポ担当への受け渡しの案内を載せる。 deny 自体は変えない
 * (INV-6: 担当への受け渡しで deny を回避しない)。 モデルは拒否理由を受け取るので reason にも併記する。
 */
function attachRepoAgentGuidance(
  verdict: { reason: string; hits: Array<{ rule: string; decision: string; suggestion?: string }> },
  guidance: (input: RepoAgentGateInput) => string | null,
  input: RepoAgentGateInput,
): void {
  let text: string | null = null;
  try {
    text = guidance(input);
  } catch (e) {
    // 案内の失敗でゲートの判定 (deny) を変えない。 失敗はログで観測する。
    hlog.warn({ err: (e as Error).message, session_id: input.sessionId }, "repo-agent guidance failed");
  }
  if (!text) return;
  const hit = verdict.hits.find((candidate) => candidate.decision === "deny" && isRepoMismatchDenial(candidate));
  if (hit) hit.suggestion = text;
  verdict.reason = `${verdict.reason}\n\n${text}`;
}

function compactBlackboxMeta(meta: HarnessBlackboxMeta | undefined): Record<string, unknown> | undefined {
  if (!meta) return undefined;
  return {
    domain: meta.domain,
    decision_id: meta.decision_id,
    engine_source: meta.engine_source,
    status: meta.status,
    rule_id: meta.rule_id,
    confidence: meta.confidence,
  };
}

/**
 * 監査記録のラッパ。 書き込み失敗は握りつぶさず stderr に surface し、 失敗フラグを返す
 * ([[feedback_no_error_swallow]])。 証跡が落ちることは強制の保証が崩れることなので必ず気づかせる。
 */
function recordSafe(
  audit: HarnessAuditRepo,
  input: Parameters<HarnessAuditRepo["record"]>[0],
): { ok: boolean; error?: string } {
  try {
    audit.record(input);
    return { ok: true };
  } catch (e) {
    const msg = (e as Error).message;
    console.error(`[harness/audit] 監査記録に失敗 (event=${input.event} decision=${input.decision}): ${msg}`);
    return { ok: false, error: msg };
  }
}

export function harnessSessionRouter(deps: HarnessSessionApiDeps): Hono {
  const app = new Hono();

  /** セッションへ渡す自然文ルール: 全体 → 部署 → チーム (spec/feature/departments.md §6)。 */
  const sessionRules = (sessionId: string | undefined): IntentHarnessRule[] => {
    const context = sessionId ? deps.sessionContext?.(sessionId) ?? null : null;
    const scope = { teamId: context?.teamId ?? null, departmentId: context?.departmentId ?? null };
    const department = scope.departmentId ? deps.departmentRules?.(scope.departmentId) ?? null : null;
    return layerSessionRules(deps.rules.listForScope(scope), scope, department);
  };

  app.get("/health", (c) => c.json({
    ok: true,
    predicates: DEFAULT_PREDICATES.length,
    blackbox: deps.blackbox
      ? { enabled: true, domains: HARNESS_BLACKBOX_DOMAINS }
      : { enabled: false },
  }));

  // 操作 1 件を判定する。 deny は hook が操作をブロックする。
  app.post("/gate", async (c) => {
    const t0 = Date.now();
    const body = await c.req.json().catch(() => null);
    const parsed = GateSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const { action, session_id, hook } = parsed.data;
    if (session_id && deps.consultationSafety) {
      const safety = await deps.consultationSafety.check({ sessionId: session_id, phase: "tool", tool: action.tool,
        text: action.command ?? action.filePath ?? "" });
      if (safety.blocked) return c.json({ decision: "deny", blocked: true, reason: "相談の情報保護境界でブロックしました。",
        hits: [{ rule: `consultation-${safety.reason}`, decision: "deny", reason: "相談の情報保護境界でブロックしました。" }] });
    }

    // editedRepos はサーバ側で蓄積する (監査ログ = 状態源)。 hook は per-action の cwd/branch を
    // 送るだけの薄い腕に保ち、 セッション横断の集合管理は Concordia が持つ。 過去の編集ツール
    // イベントが触ったリポ root の集合に、 今回が編集ツールなら現在 repo を足して maxReposWarn に渡す。
    const repo = action.cwd ?? "";
    const editedRepos = [...deps.audit.distinctEditedRepos(session_id ?? "")];
    // gate はツール実行ごとに呼ばれる。 全カラム 1000 行の取得は毎回 ~200ms の同期ブロック
    // だったので、 index に乗る 1 カラム DISTINCT (editedFilePaths) へ置き換える。
    const editedFiles = session_id ? [...deps.audit.editedFilePaths(session_id)] : [];
    if (isEditTool(action.tool) && action.filePath && !editedFiles.includes(action.filePath)) editedFiles.push(action.filePath);
    if (repo && isEditTool(action.tool) && !editedRepos.includes(repo)) editedRepos.push(repo);

    // 作業対象スコープ (outside-scope 述語用)。 hook が action.project を明示していればそれを
    // 優先し、 無ければ session の target_project / repo_path を Concordia 側で解決する
    // (hook は薄い腕に保つ = セッション状態源は Concordia)。
    const targetProject = action.project ?? (session_id ? deps.sessionScope?.(session_id) ?? undefined : undefined);

    const sessionContext = session_id ? deps.sessionContext?.(session_id) ?? null : null;
    const enrichedAction: HarnessAction = {
      ...action,
      editedRepos,
      targetProject,
      sessionModel: sessionContext?.model,
      implUnlocked: sessionContext?.implUnlocked,
      isWorktree: action.isWorktree ?? sessionContext?.isWorktree,
      contractScopeDirs: sessionContext?.contractScopeDirs,
      teamTestPolicy: sessionContext?.teamTestPolicy,
      teamWorktreePolicy: sessionContext?.teamWorktreePolicy,
      teamVisibility: sessionContext?.teamVisibility,
      readOnlyInquiry: sessionContext?.readOnlyInquiry,
      useCaseReadOnly: sessionContext?.useCaseReadOnly,
      inquiryCaseId: sessionContext?.inquiryCaseId,
      inquiryApiBaseUrl: sessionContext?.inquiryApiBaseUrl,
      inquiryReadRoot: sessionContext?.inquiryReadRoot,
      inquiryAllowedRunIds: sessionContext?.inquiryAllowedRunIds,
      editedFiles,
    };
    // `git -C <path> push` は送り先 checkout のブランチで判定する。 hook の申告でなく Cc が読む。
    if (action.tool === "Bash") {
      enrichedAction.pushDirectoryBranches = await readPushDirectoryBranches(action.command, action.cwd);
    }
    // 設定は都度解決する (WebUI / env の変更を再起動なしで反映)。
    const mainPushAllowlist = deps.mainPushAllowlist?.() ?? [];
    let policy: ProjectHarnessPolicy | undefined;
    try {
      policy = action.cwd ? await deps.projectPolicy?.(action.cwd) : undefined;
    } catch (e) {
      // 既知の bind 失敗 (detached HEAD = unnamed_branch 等) は素の 5xx にせず、理由付きの deny で返す。
      // 判定は緩めない (deny のまま)。 local_policy は返さないので hook のキャッシュも更新されない。
      if (!(e instanceof ImplementationBindFailure)) throw e;
      const denial = bindFailureDenial(e);
      recordSafe(deps.audit, {
        session_id, project: action.project, hook: hook ?? "gate", event: "block",
        tool: action.tool, action: action.command ?? action.filePath ?? "", repo,
        rule: denial.hits[0]!.rule, decision: "deny", reason: denial.reason,
        detail: { hits: denial.hits, branch: action.branch, error: denial.error, stage: denial.stage }, ms: Date.now() - t0,
      });
      return c.json(denial);
    }
    // contract opt-in の効果はここだけ: 契約が解決できない (undefined) 場合を fail-closed の
    // false に倒し、 contractIncomplete に deny させる。 未選択プロジェクトは undefined のまま
    // = 追加要件を強制しない。 どちらの場合も述語セット自体は削らない (project-policy.ts 参照)。
    // 未選択プロジェクトは undefined (= contract-incomplete を評価しない)。 false にすると契約を
    // seed しない全プロジェクトのコード編集が一律 deny になる (2026-09-16 supervisor 実走で確認)。
    enrichedAction.contractComplete = policy?.contract ? sessionContext?.contractComplete === true : undefined;
    enrichedAction.projectRegistered = policy ? policy.registered === true : undefined;
    const basePredicates = projectPredicates(withMainPushAllowlist(mainPushAllowlist, DEFAULT_PREDICATES), policy);
    const predicates = deps.strongImplModels
      ? [...basePredicates, makeStrongModelImplPredicate(deps.strongImplModels())]
      : basePredicates;
    const branchHit = session_id ? await deps.taskBranches?.gate(session_id, enrichedAction) : null;
    const deterministic = evaluateAction(enrichedAction, branchHit ? [...predicates, () => branchHit] : predicates);
    const acceptance = acceptanceRequirements(policy);
    if (acceptance.length && action.cwd && /\bgit\s+(?:[^\r\n]*\s)?(?:commit|push)\b|\/v1\/prs\/local|\bimplement\s+submit\b/i.test(action.command ?? "")) {
      const evidence = await inspectCodeAcceptance(action.cwd, policy);
      if (!evidence.ok) {
        const reason = `コード受入条件未達: ${evidence.missing.slice(0, 12).join("; ")}`;
        deterministic.hits.push({ rule: "code-acceptance", decision: "deny", reason });
        deterministic.decision = "deny"; deterministic.blocked = true; deterministic.reason += ` / ${reason}`;
      }
    } else if (acceptance.length && action.filePath) {
      deterministic.hits.push({ rule: "code-acceptance-requirements", decision: "warn", reason: `提出までに必要: ${acceptance.join("、")}; 実行結果は別途検証する。` });
      if (deterministic.decision === "allow") deterministic.decision = "warn";
    }
    if (needsDddEvidence(action, policy)
      && !(await hasDddEvidenceAsync(await resolveDddEvidenceRoot(action.cwd!, action.filePath!), action.filePath!))) {
      deterministic.hits.push({ rule: "ddd-evidence", decision: "deny", reason: DDD_INSTRUCTION });
      deterministic.decision = "deny";
      deterministic.blocked = true;
      deterministic.reason += ` / ${DDD_INSTRUCTION}`;
    }
    if (session_id && deps.budgetGate) {
      const budget = await deps.budgetGate(session_id).catch((e: unknown) => {
        hlog.warn({ err: (e as Error).message, session_id }, "usage budget gate failed");
        return { deny: false as const };
      });
      if (budget.deny) {
        deterministic.hits.push({ rule: "usage-budget", decision: "deny", reason: budget.reason });
        deterministic.decision = "deny";
        deterministic.blocked = true;
        deterministic.reason += ` / ${budget.reason}`;
      }
    }
    let verdict = deterministic;
    let blackbox: Awaited<ReturnType<HarnessBlackboxService["decideGate"]>> | undefined;
    let blackboxError: string | undefined;
    if (deps.blackbox) {
      try {
        blackbox = await deps.blackbox.decideGate({
          action: enrichedAction,
          editedRepos,
          verdict: deterministic,
          session_id,
          hook: hook ?? "gate",
          mainPushAllowlist,
        });
        // 決定的 deny は強制境界の正本。学習ルールが誤って allow/warn を返しても
        // 問診 read-only や main push 禁止を降格させない。
        verdict = deterministic.decision === "deny" ? deterministic : blackbox.verdict;
      } catch (e) {
        blackboxError = (e as Error).message;
        hlog.warn({ err: blackboxError, session_id, hook: hook ?? "gate" }, "harness blackbox gate failed");
      }
    }
    // TB-ROOT-CMD: 決定的・学習ルールの両方を集約した後に適用する (ずれ系 rule だけを下げ、安全境界は残す)。
    const relaxRoots = deps.workspaceRootCommandRelaxRoots?.() ?? [];
    if (relaxRoots.length > 0) {
      const before = verdict;
      verdict = relaxWorkspaceRootCommand(verdict, action, relaxRoots);
      // TB-ROOT-DRIFT: 止めずに通したずれを記録する。記録の失敗でゲートの判定は変えない。
      if (verdict !== before && session_id && action.cwd && deps.recordRootCommandDrift) {
        const rules = before.hits.filter((hit) => hit.decision === "deny" && WORKSPACE_ROOT_RELAXABLE_RULES.has(hit.rule))
          .map((hit) => hit.rule);
        try { deps.recordRootCommandDrift(session_id, { repo: action.cwd, branch: action.branch ?? null, rules }); }
        catch (e) { hlog.warn({ err: (e as Error).message, session_id }, "root command drift record failed"); }
      }
    }
    if (verdict.decision === "deny" && session_id && deps.repoAgentGuidance) {
      attachRepoAgentGuidance(verdict, deps.repoAgentGuidance, {
        sessionId: session_id, hits: verdict.hits, cwd: action.cwd ?? null, filePath: action.filePath ?? null,
      });
    }
    const event: HarnessAuditEvent = verdict.decision === "deny" ? "block" : "gate";
    // 当たった hit の代表 rule (最悪 decision のもの)。
    const lead = verdict.hits.find((h) => h.decision === verdict.decision);
    if (lead?.rule === "strong-model-impl" && session_id) {
      notifyUserDecision({
        kind: "impl-unlock",
        targetSessionId: session_id,
        mentionUserId: deps.mentionUserId?.(),
        text: "強推論モデルによる直接実装をブロックしました。delegation に委託するか、承認後に impl-unlock してください。",
      });
    }

    const rec = recordSafe(deps.audit, {
      session_id, project: action.project, hook: hook ?? "gate", event,
      tool: action.tool, action: action.command ?? action.filePath ?? "", repo,
      rule: lead?.rule ?? "", decision: verdict.decision as HarnessAuditDecision,
      reason: verdict.reason,
      detail: {
        hits: verdict.hits,
        branch: action.branch,
        deterministic,
        blackbox: compactBlackboxMeta(blackbox?.meta),
        ...(blackboxError ? { blackbox_error: blackboxError } : {}),
      },
      ms: Date.now() - t0,
    });

    const gateLevel: VgLevel = verdict.decision === "deny" ? "warn" : verdict.decision === "warn" ? "info" : "debug";
    emit(gateLevel, `harness gate ${verdict.decision}${lead?.rule ? `: ${lead.rule}` : ""}`, {
      session_id, hook: hook ?? "gate", tool: action.tool, repo, branch: action.branch,
      decision: verdict.decision, rules: verdict.hits.map((h) => h.rule), editedRepos: editedRepos.length,
      audit_ok: rec.ok,
      blackbox_source: blackbox?.meta.engine_source,
      blackbox_decision_id: blackbox?.meta.decision_id,
      ms: Date.now() - t0,
    });

    return c.json({
      decision: verdict.decision,
      blocked: verdict.blocked,
      reason: verdict.reason,
      hits: verdict.hits,
      audit_ok: rec.ok,
      ...(blackbox ? { blackbox: blackbox.meta } : {}),
      local_policy: {
        version: 1, capturedAt: Date.now(), sessionId: session_id ?? "", repo: action.cwd ?? "", branch: action.branch ?? "",
        context: { ...sessionContext, contractComplete: enrichedAction.contractComplete }, policy, mainPushAllowlist, strongImplModels: deps.strongImplModels?.() ?? [],
        editedRepos, editedFiles, taskBranchLiveRequired: Boolean(deps.taskBranches),
      },
      ...(blackboxError ? { blackbox_error: blackboxError } : {}),
      ...(rec.error ? { audit_error: rec.error } : {}),
    });
  });

  // 着手前のハーネスルール供給 (supply / inject)。 有効な block/allow ルールと決定的述語を返す。
  app.post("/context", async (c) => {
    const t0 = Date.now();
    const body = await c.req.json().catch(() => null);
    const parsed = ContextSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const { task, project, session_id } = parsed.data;

    const rules = sessionRules(session_id);
    const projectPolicy = session_id ? deps.sessionContext?.(session_id)?.projectPolicy : undefined;
    if (projectPolicy?.ddd) rules.push({ kind: "block", title: "DDD実装方針", description: DDD_INSTRUCTION });
    // 起動 inject と同じ手順を着手前 supply にも載せる (旗の真偽値だけでは手順が伝わらない)。
    const guidance = projectPolicy ? buildProcessGuidance({ ddd: projectPolicy.ddd, workContract: projectPolicy.contract,
      tests: projectPolicy.testsRequired === true, ontime: projectPolicy.ontimeTestsRequired === true }) : null;
    if (guidance) rules.push({ kind: "block", title: "DDD/契約プロセス", description: guidance });
    const gates = DEFAULT_PREDICATES.map((p) => p.name);

    recordSafe(deps.audit, {
      session_id, project, hook: "supply", event: "inject", decision: "allow",
      action: (task ?? "").slice(0, 200), reason: `rules:${rules.length} gates:${gates.length}`, ms: Date.now() - t0,
    });

    emit("info", "harness supply", { session_id, project, rules: rules.length, gates: gates.length, ms: Date.now() - t0 });

    return c.json({
      rules,
      gates,
      // stats だけを引く (snapshot は使わない listPending / listRules まで走らせる。 FS-11 P0-b)。
      ...(deps.blackbox ? { blackbox: deps.blackbox.stats(HARNESS_BLACKBOX_DOMAINS.gate, 25) } : {}),
    });
  });

  // per-prompt 意図判定 (Sonnet)。 着手前に自然文ルールへの抵触を助言する advisory 層。
  // runClaude 未注入なら opt-in 無効として enabled:false を返す (per-action ゲートは別途常時稼働)。
  app.post("/intent", async (c) => {
    const t0 = Date.now();
    const body = await c.req.json().catch(() => null);
    const parsed = IntentSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const { prompt, project, branch, session_id } = parsed.data;

    const rules: IntentHarnessRule[] = sessionRules(session_id);
    const gates = DEFAULT_PREDICATES.map((p) => p.name);
    const submittedTask = session_id ? deps.taskBranches?.beginClassification(session_id, prompt) ?? null : null;
    const intentContext: PromptIntentContext = { prompt, project, branch, rules, gates,
      submittedTask: submittedTask ? describeSubmittedTask(submittedTask) : undefined };
    const mode = promptAnalyzerMode();
    const analyzed = mode === "off"
      ? heuristicPromptAnalysis(intentContext)
      : (mode === "haiku" || mode === "claude" || mode === "sonnet") && deps.runClaude
        ? await analyzePromptWithClaudeModel(intentContext, deps.runClaude, { model: mode === "haiku" ? "haiku" : INTENT_MODEL })
        : await analyzePromptWithLocalLlm(intentContext);
    const { raw, analysis, source } = analyzed;
    // 決定的に same-task と確定した指示は、分類器の結果で上書きしない。
    const taskRelation = submittedTask?.decided ? "same-task" : analysis.task_relation ?? "unknown";
    if (session_id && !submittedTask?.decided) deps.taskBranches?.classify(session_id, submittedTask, taskRelation);
    const workflowGuides = workflowGuidance(prompt, analysis.search_tags, {
      openBountyEvents: deps.openBountyEvents?.() ?? [], project: project ?? null,
    });
    let verdict = analyzed.verdict;
    let blackbox: Awaited<ReturnType<HarnessBlackboxService["decideIntent"]>> | undefined;
    let blackboxError: string | undefined;
    if (deps.blackbox) {
      try {
        blackbox = await deps.blackbox.decideIntent({ prompt, project, branch, source, verdict, analysis });
        verdict = blackbox.verdict;
      } catch (e) {
        blackboxError = (e as Error).message;
        hlog.warn({ err: blackboxError, session_id, project }, "harness blackbox intent failed");
      }
    }
    const branchWarning = deps.taskBranches ? taskStartWarning(branch) : "";
    const taskWarning = submittedTask && taskRelation !== "same-task"
      ? "PR提出後の別作業または同一作業か未確認です。ローカルmain起点で作業を分離し、実ブランチと登録タスクを照合してください。" : "";
    if (branchWarning || taskWarning) verdict = { ...verdict, decision: "warn",
      concerns: [...verdict.concerns, "task-branch-boundary"],
      advice: [verdict.advice, branchWarning, taskWarning].filter(Boolean).join("\n") };
    const research = promptResearchEnabled()
      ? await collectPromptResearch(analysis, { prompt, project })
      : { enabled: false, threshold: 0, query_terms: [], projects: [], anatomia: [], thaleia: [] };

    const rec = recordSafe(deps.audit, {
      session_id, project, hook: "intent", event: "start_prompt",
      action: prompt.slice(0, 200), rule: verdict.concerns[0] ?? "",
      decision: verdict.decision as HarnessAuditDecision,
      reason: verdict.advice || verdict.intent,
      detail: {
        risk: verdict.risk,
        concerns: verdict.concerns,
        intent: verdict.intent,
        source,
        search_tags: analysis.search_tags,
        target_services: analysis.target_services,
        safety: analysis.safety,
        research,
        workflow_guidance: workflowGuides,
        blackbox: compactBlackboxMeta(blackbox?.meta),
        ...(blackboxError ? { blackbox_error: blackboxError } : {}),
        raw: raw.slice(0, 2000),
      },
      ms: Date.now() - t0,
    });

    const intentLevel: VgLevel = verdict.decision === "warn" ? "warn" : "info";
    emit(intentLevel, `harness intent ${verdict.decision} (risk=${verdict.risk})`, {
      session_id, project, branch, decision: verdict.decision, risk: verdict.risk,
      concerns: verdict.concerns, intent: verdict.intent.slice(0, 120), source, search_tags: analysis.search_tags, target_services: analysis.target_services, safety: analysis.safety.level, research_enabled: research.enabled,
      blackbox_source: blackbox?.meta.engine_source,
      blackbox_decision_id: blackbox?.meta.decision_id,
      ms: Date.now() - t0,
    });

    return c.json({
      enabled: true,
      source,
      ...verdict,
      search_tags: analysis.search_tags,
      target_services: analysis.target_services,
      safety: analysis.safety,
      research,
      workflow_guidance: workflowGuides,
      audit_ok: rec.ok,
      ...(blackbox ? { blackbox: blackbox.meta } : {}),
      ...(blackboxError ? { blackbox_error: blackboxError } : {}),
      ...(rec.error ? { audit_error: rec.error } : {}),
    });
  });

  app.post("/blackbox/verdict", async (c) => {
    if (!deps.blackbox) return c.json({ enabled: false, error: "blackbox_disabled" }, 503);
    const body = await c.req.json().catch(() => null);
    const parsed = BlackboxVerdictSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const out = deps.blackbox.recordVerdict(parsed.data.decision_id, parsed.data.verdict);
    return c.json({ ok: out.ok, rule_updated: out.ruleUpdated ?? null });
  });

  app.get("/audit", (c) => {
    const session_id = c.req.query("session_id") || undefined;
    const decisionRaw = c.req.query("decision");
    const eventRaw = c.req.query("event");
    const limitRaw = Number(c.req.query("limit") ?? 100);
    const decision = (["allow", "deny", "warn"] as const).includes(decisionRaw as HarnessAuditDecision)
      ? (decisionRaw as HarnessAuditDecision) : undefined;
    const event = (["inject", "gate", "block", "start_prompt", "override"] as const).includes(eventRaw as HarnessAuditEvent)
      ? (eventRaw as HarnessAuditEvent) : undefined;
    const limit = Math.max(1, Math.min(1000, isFinite(limitRaw) ? limitRaw : 100));
    return c.json({
      audit: deps.audit.recent({ session_id, decision, event, limit }),
      summary: deps.audit.summary(),
    });
  });

  return app;
}
