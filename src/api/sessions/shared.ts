import { CONSULT_API_METADATA_KEY } from "../../consultation/api/consult-api-session.js";
import { LAUNCH_ORIGIN_METADATA_KEY } from "../../personal-contract/launch-origin.js";
import {
  OWNER_STAMP_VERIFIED_METADATA_KEY,
  SESSION_SECRET_HASH_METADATA_KEY,
  stripSecretSessionMetadata,
} from "../../personal-contract/session-secret.js";
import { OWNER_TICKET_ID_METADATA_KEY } from "../../personal-contract/owner-ticket.js";
import { LAUNCH_PROPOSAL_ID_METADATA_KEY } from "../../launch-proposals/proposal-domain.js";
import { OWNER_ENTRY_METADATA_KEY } from "../../owner-widget-entry/owner-entry-policy.js";
import { SESSION_ACCOUNT_METADATA_KEY } from "../../conversation-hold/hold-policy.js";
import { z } from "zod";
import type { SessionRow } from "../../shared/types.js";
import { fetchFromLictor } from "../../control/lictor-proxy.js";
import type { SpawnProvider } from "../../control/spawner.js";
import { createChildLogger } from "../../shared/logger.js";
import { REACTION_WORKFLOW_SOURCE } from "../../shared/injection-provenance.js";
import { InjectionProvenanceSchema } from "../../shared/injection-provenance-schema.js";
import { buildProgressStatusDocument } from "../../session-plan/progress-status-document.js";
import { readSessionWorkPhase, WORK_PHASE_KEY } from "../../work/session-work-phase.js";
import { SESSION_TASK_LINKS_KEY } from "../../work/session-task-links.js";
import { HUMAN_WAIT_KEY } from "../../control/human-wait.js";

export const log = createChildLogger("sessions-api");

/**
 * transcript-frame に乗ってくる user input 1 件分のログ出力上限.
 * 長文プロンプトの 1 回貼り付けが ~数 KB に達することがあるので、
 * 個人情報やシークレットを大量に流さないよう冒頭だけ残す.
 */
export const PROMPT_LOG_PREVIEW_CHARS = 200;
export const INACTIVE_TRANSCRIPT_LOG_WINDOW_MS = 30_000;
export const inactiveTranscriptPostLogState = new Map<string, { lastAt: number; suppressed: number }>();
/** DELETE 後 force-exit の猶予。 これを過ぎても lictor_pid 生存なら強制 kill する。 */
export const FORCE_EXIT_GRACE_MS = 5000;

/** 後継セッションへ流す引き継ぎ inject の source と見出し (実体は control 層)。 */
export {
  HANDOVER_INJECT_SOURCE,
  HANDOVER_REINJECT_HEADER,
  RELICTOR_INJECT_SOURCE,
  RELICTOR_REINJECT_HEADER,
} from "../../control/succession/successor-brief.js";

/** Concordia の provider 名 → spawn (Lictor launcher) provider 名。 spawn 不可は null。 */
export function toSpawnProvider(provider: string): SpawnProvider | null {
  switch (provider) {
    case "claude-code":
      return "claude";
    case "codex-cli":
      return "codex";
    case "codex-sdk":
      return "codex-sdk";
    case "gemini-cli":
      return "gemini";
    // Lictor の agy provider (Antigravity CLI、 Gemini 4 Neon 等) は concordiaProvider
    // "antigravity-cli" で登録してくる。 spawn 時は `lictor agy`。
    case "antigravity-cli":
      return "agy";
    case "grok-cli":
      return "grok";
    default:
      return null;
  }
}

// consult_api: 相談 API の印 (依頼者・受ける範囲)。 Cc 自身が登録するときだけ書く (consult-api-session.ts)。
const WritableMetadataSchema = z.record(z.unknown()).refine(
  (metadata) => !Object.prototype.hasOwnProperty.call(metadata, WORK_PHASE_KEY)
    && !Object.prototype.hasOwnProperty.call(metadata, SESSION_TASK_LINKS_KEY)
    && !Object.prototype.hasOwnProperty.call(metadata, HUMAN_WAIT_KEY)
    && !Object.prototype.hasOwnProperty.call(metadata, CONSULT_API_METADATA_KEY)
    // 起動の起点と契約の印・本人の券 ID・起動提案 ID は Cc が決める。セッション側からは書けない (spec/feature/personal-contract-auto-stop.md)。
    && !Object.prototype.hasOwnProperty.call(metadata, LAUNCH_ORIGIN_METADATA_KEY)
    && !Object.prototype.hasOwnProperty.call(metadata, OWNER_TICKET_ID_METADATA_KEY)
    && !Object.prototype.hasOwnProperty.call(metadata, LAUNCH_PROPOSAL_ID_METADATA_KEY)
    && !Object.prototype.hasOwnProperty.call(metadata, OWNER_ENTRY_METADATA_KEY)
    && !Object.prototype.hasOwnProperty.call(metadata, SESSION_ACCOUNT_METADATA_KEY)
    // セッション秘密ハッシュと本人の印検証済みフラグも Cc だけが焼く。外部書き込み禁止 (段 6)。
    && !Object.prototype.hasOwnProperty.call(metadata, SESSION_SECRET_HASH_METADATA_KEY)
    && !Object.prototype.hasOwnProperty.call(metadata, OWNER_STAMP_VERIFIED_METADATA_KEY),
  "protected session metadata must use its dedicated API",
);

export const StartSchema = z.object({
  id: z.string().min(1).max(128),
  provider: z.enum(["claude-code", "gemini-cli", "antigravity-cli", "grok-cli", "codex-cli", "codex-sdk", "local-llm", "unknown"]),
  repo_path: z.string().min(1),
  repo_origin: z.string().nullable().optional(),
  branch: z.string().nullable().optional(),
  host: z.string().min(1),
  transcript_path: z.string().nullable().optional(),
  metadata: WritableMetadataSchema.optional(),
  /** 作業衝突監視で使う「実際に扱う個別プロジェクト」の宣言 (conflict-scope.ts)。 */
  target_project: z.string().nullable().optional(),
  active_repos: z.array(z.string().min(1)).optional(),
});

export const PatchSchema = z.object({
  current_task: z.string().optional(),
  branch: z.string().optional(),
  repo_path: z.string().min(1).optional(),
  repo_origin: z.string().nullable().optional(),
  /**
   * provider が実際に書いている transcript JSONL の絶対パス。 Lictor が SessionStart hook
   * の権威報告を受けて post-spawn に届ける (register 時点では未確定のことがある)。
   * コンテキスト推定 (cost/context-estimate.ts) が時刻マッチ推測より優先して読む。
   */
  transcript_path: z.string().nullable().optional(),
  /**
   * 作業衝突監視のスコープ宣言。 cwd がワークスペースルート (umbrella) でも、 ここで
   * 個別プロジェクト (repo path 推奨) を宣言すればそのプロジェクト単位で衝突判定する。
   * null で宣言解除 (repo_path 判定に戻す)。 (conflict-scope.ts)
   */
  target_project: z.string().nullable().optional(),
  active_repos: z.array(z.string().min(1)).optional(),
  /**
   * Shallow merge into session.metadata. Use `null` value to delete a key.
   * Lictor uses this post-spawn to publish `lictor_port` once the sidecar
   * is bound (the initial register happens BEFORE the port is known).
   */
  metadata: WritableMetadataSchema.optional(),
});

export const EventSchema = z.object({
  kind: z.string().min(1).max(64),
  payload: z.record(z.unknown()).optional(),
  ts: z.number().int().positive().optional(),
});

export const InjectSchema = z.object({
  text: z.string().min(1).max(4000),
  source: z.string().min(1).max(120).optional(),
  // 人間入力者の表示名 (ingress が付与)。参加者レジストリ登録 + ミラー発言者明示に使う。
  author_label: z.string().min(1).max(120).optional(),
  provenance: InjectionProvenanceSchema.optional(),
}).superRefine((value, ctx) => {
  if (value.provenance && value.source !== REACTION_WORKFLOW_SOURCE) {
    ctx.addIssue({
      code: z.ZodIssueCode.custom,
      path: ["provenance"],
      message: `provenance requires source=${REACTION_WORKFLOW_SOURCE}`,
    });
  }
});

// セッションのゴール設定 (/co-goal)。 mode 明示 / 自由文どちらか or 両方。
export const GoalSchema = z.object({
  mode: z.enum(["complete", "scoped", "watch"]).optional(),
  text: z.string().max(500).optional(),
});

export const TranscriptFrameSchema = z.object({
  seq: z.number().int().nonnegative(),
  kind: z.string().min(1).max(64),
  payload: z.unknown(),
});

export const PermissionRequestSchema = z.object({
  request_id: z.string().min(1).max(128),
  tool_name: z.string().min(1).max(128),
  tool_input: z.unknown(),
});

export const PermissionResponseSchema = z.object({
  request_id: z.string().min(1).max(128),
  decision: z.enum(["allow", "deny", "ask"]),
  reason: z.string().max(2000).optional(),
  /** 押した人 (Bot が内部トークン付きで付ける)。個人契約のセッションでは持ち主のときだけ受ける (qa-actor.ts)。 */
  actor: z.object({ platform: z.enum(["discord", "slack"]), user_id: z.string().min(1).max(64) }).optional(),
});

/**
 * Body for POST /v1/sessions/:id/title-suggestion.
 * 上限 200 char は OSC タイトルの実用幅 + 多バイト混在を考慮して広めに取る.
 * 実際の rename は Lictor 側の sanitizer (32 char cap) が決める.
 */
export const TitleSuggestionSchema = z.object({
  text: z.string().min(1).max(200),
});
// /:id/title 用 (window-title hook / rename コマンドから。Lictor へは転送しない)。
export const TitleSetSchema = z.object({
  text: z.string().min(1).max(200),
});
// AskUserQuestion option は旧形式 string と新形式 {label, description?} の
// 両方を受け入れる. 内部 (DB / Discord embed) では正規化された {label, description?} で扱う.
export const PendingQuestionOptionSchema = z.union([
  z.string().min(1).max(80),
  z.object({
    label: z.string().min(1).max(80),
    description: z.string().min(1).max(200).optional(),
  }),
]);
export const PendingQuestionSchema = z.object({
  question: z.string().min(1).max(2000),
  human_action: z.string().max(2000).optional(),
  options: z.array(PendingQuestionOptionSchema).min(1).max(25),
  multi_select: z.boolean().optional(),
  kind: z.enum(["question", "plan_approval"]).optional(),
  provider_request_id: z.string().trim().min(1).max(200).optional(),
}).refine((body) => body.kind !== "plan_approval" || !!body.provider_request_id, {
  message: "plan_approval requires provider_request_id",
});
// 回答は 3 形態のいずれか: 単一 (answer_index) / 複数 (answer_indices) / 自由文 (other_text)。
/**
 * 親 (委託元) が裁けない委託質問を人間へ上げる要求。 note は「なぜ判断できないか」で、
 * 人間向けカードの本文に足される (前提を知らない人間に判断材料を渡すため)。
 */
export const EscalateQuestionSchema = z.object({
  question_id: z.number().int().positive(),
  note: z.string().max(2000).optional(),
});

export const AnswerQuestionSchema = z
  .object({
    question_id: z.number().int().positive(),
    answer_index: z.number().int().min(0).max(24).optional(),
    answer_indices: z.array(z.number().int().min(0).max(24)).min(1).max(25).optional(),
    other_text: z.string().min(1).max(2000).optional(),
    /** 回答者 (Discord・Slack の入口が gateway の認証済み ID を渡す)。 */
    answerer: z.object({ platform: z.enum(["discord", "slack"]), user_id: z.string().min(1).max(64) }).optional(),
  })
  .refine(
    (d) => d.answer_index !== undefined || d.answer_indices !== undefined || d.other_text !== undefined,
    { message: "one of answer_index / answer_indices / other_text required" },
  );

export const ForkSchema = z.object({
  /** Claude per-message uuid to resume from. Comes from the transcript frame's payload.claude_uuid. */
  claude_uuid: z.string().min(1).max(128),
  /** Working directory for the new session. Defaults to parent's repo_path. */
  cwd: z.string().min(1).optional(),
  /** Window vs tab — passed through to wt.exe spawner. */
  mode: z.enum(["tab", "window"]).optional(),
});


export function buildAdvisory(session: SessionRow, peers: SessionRow[]) {
  const sameBranchPeers = peers.filter((p) => p.branch && p.branch === session.branch);
  const branchConflict = sameBranchPeers.length > 0;
  const shortId = session.id.slice(0, 8);
  const repoBase = session.repo_path.split(/[/\\]/).pop() ?? "repo";
  const worktreeCommand = branchConflict
    ? `git worktree add ../${repoBase}-${shortId} ${session.branch ?? "HEAD"}`
    : null;
  return {
    active_peer_count: peers.length,
    active_peer_ids: peers.map((p) => p.id),
    branch_conflict: branchConflict,
    recommend_worktree: branchConflict,
    worktree_command: worktreeCommand,
  };
}

export function serializeSession(s: SessionRow) {
  const workPhase = readSessionWorkPhase(s);
  const metadata = s.metadata ? stripSecretSessionMetadata(safeParse(s.metadata)) : null;
  return {
    id: s.id,
    provider: s.provider,
    repo_path: s.repo_path,
    repo_origin: s.repo_origin,
    target_project: s.target_project ?? null,
    branch: s.branch,
    host: s.host,
    team_id: s.team_id ?? null,
    department_id: s.department_id ?? null,
    started_at: s.started_at,
    ended_at: s.ended_at,
    status: s.status,
    last_seen_at: s.last_seen_at,
    current_task: s.current_task,
    work_phase: workPhase,
    progress_status: buildProgressStatusDocument(metadata, workPhase),
    escalation_mode: (s.escalation_mode ?? 0) === 1,
    metadata,
  };
}

/**
 * sessions 行が sweeper (purgeStale) で消えても transcript_logs が残っている
 * 孤児セッション向けの、 閲覧用 synthetic session. serializeSession と同形.
 * 開始/終了は transcript の ts レンジ、 status は誤操作防止のため abandoned 扱い.
 */
export function syntheticPurgedSession(id: string, span: { first_ts: number; last_ts: number }) {
  return {
    id,
    provider: "purged",
    repo_path: null,
    repo_origin: null,
    branch: null,
    host: null,
    team_id: null,
    department_id: null,
    started_at: span.first_ts,
    ended_at: span.last_ts,
    status: "abandoned" as const,
    last_seen_at: span.last_ts,
    current_task: "(session purged — transcript ログのみ保持)",
    metadata: { synthetic: true, purged: true },
  };
}

export async function proxyGet(
  c: { json: (body: any, status: any) => Response },
  port: number,
  path: string,
  timeoutMs?: number,
): Promise<Response> {
  let upstream: Response;
  try {
    upstream = await fetchFromLictor(port, path, {
      method: "GET",
      ...(timeoutMs === undefined ? {} : { signal: AbortSignal.timeout(timeoutMs) }),
    });
  } catch (err) {
    return c.json({ error: `lictor unreachable: ${(err as Error).message}` }, 502 as 502);
  }
  const text = await upstream.text();
  let body: unknown;
  try { body = JSON.parse(text); } catch { body = { raw: text }; }
  return c.json(body, upstream.status as 200);
}

export function nowSec(): number {
  return Math.floor(Date.now() / 1000);
}

/**
 * 生きた traffic (event / heartbeat / patch) を送ってきた lost セッションを active へ戻す。
 * lost への遷移は sweeper 側 (WS 切断 + last_seen 停滞) で起きるが、 従来は SessionStart
 * しか active へ戻す経路がなく、 一度 lost になった健全セッションが「lost のまま固定 →
 * purgeStale で行 DELETE → reaper が孤児と誤認して生きている process tree を kill」 という
 * 連鎖で殺されていた。 traffic があれば生きている証拠なので、 ここで復帰させて連鎖を断つ。
 * (ended / abandoned は意図的な状態なので対象外。 lost のみ復帰させる。)
 */
export async function reviveIfLost(
  repo: {
    setStatus: (id: string, status: "active", ts: number) => void | Promise<void>;
    appendEvent: (ev: { session_id: string; ts: number; kind: string; payload: Record<string, unknown> }) => void | Promise<void>;
  },
  session: Pick<SessionRow, "id" | "status">,
  ts: number,
): Promise<boolean> {
  if (session.status !== "lost") return false;
  await repo.setStatus(session.id, "active", ts);
  await repo.appendEvent({
    session_id: session.id,
    ts,
    kind: "revive",
    payload: { from: "lost", to: "active", reason: "live traffic received" },
  });
  log.info({ session_id: session.id }, "lost session revived by live traffic");
  return true;
}

export function logInactiveTranscriptPost(
  sessionId: string,
  seq: number,
  kind: string,
  status: { sessionStatus: string; discordStatus: string | null; persisted: boolean },
): void {
  const now = Date.now();
  const prev = inactiveTranscriptPostLogState.get(sessionId);
  if (prev && now - prev.lastAt < INACTIVE_TRANSCRIPT_LOG_WINDOW_MS) {
    prev.suppressed += 1;
    return;
  }
  const suppressed = prev?.suppressed ?? 0;
  inactiveTranscriptPostLogState.set(sessionId, { lastAt: now, suppressed: 0 });
  log.warn(
    {
      session_id: sessionId,
      seq,
      kind,
      session_status: status.sessionStatus,
      discord_status: status.discordStatus,
      persisted: status.persisted,
      suppressed,
    },
    "transcript frame accepted but not broadcast for inactive session",
  );
}

export function safeParse(s: string): unknown {
  try { return JSON.parse(s); } catch { return s; }
}

export function parseMeta(s: string | null): Record<string, any> {
  if (!s) return {};
  try { return JSON.parse(s); } catch { return {}; }
}
