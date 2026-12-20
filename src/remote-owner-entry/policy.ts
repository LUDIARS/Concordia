/**
 * Concordia のリモート MCP 向け入口 (`/v1/remote-owner-entry/*`) のドメインポリシー純関数。
 *
 * - 認証判定 (`evaluateRemoteCallerAccess`): loopback 直接接続かつ `x-concordia-remote-caller` が
 *   設定済みリモート呼び出し元トークンと定数時間一致する要求だけを許可する (fail-closed)。
 * - 指示入力検証 (`parseRemoteInstructionInput`): `request_id`・`project`・`text` を必須検証し、
 *   省略時の既定値 (`stages = ["design", "implement", "refute"]`, `commander = "claude"`, `target = "hq-pc"`) と
 *   `request_id` 由来の同一性キー (`sourceKey`) を決定的に組み立てる。
 *   `issuer` は申告値として記録するだけで、認証や券の規則は変えない (CC-UL-INV-02 / CC-UL-INV-18)。
 * - 進捗投影 (`projectRemoteProposalProgress`): 提案と起動セッションの状態・作業段階・プランを読み取り専用ビューへ投影する。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 * @implements spec/plan/tasks/2026-12-19-unattended-launch-neon.md — 段 9
 */

import { z } from "zod";
import {
  DEFAULT_LAUNCH_STAGES,
  DEFAULT_LAUNCH_TARGET,
  InvalidLaunchProposalInputError,
  LAUNCH_PROPOSAL_ID_METADATA_KEY,
  LAUNCH_PROPOSAL_STATES,
  validateCommander,
  validateStages,
  validateTarget,
  type LaunchCommander,
  type LaunchProposal,
  type LaunchProposalState,
  type LaunchStage,
  type LaunchTarget,
} from "../launch-proposals/proposal-domain.js";
import {
  OWNER_ENTRY_METADATA_KEY,
  OWNER_ENTRY_REMOTE_MCP,
  deriveInstructionTitle,
} from "../owner-widget-entry/owner-entry-policy.js";
import { LAUNCH_ORIGIN_METADATA_KEY } from "../personal-contract/launch-origin.js";
import { OWNER_TICKET_ID_METADATA_KEY } from "../personal-contract/owner-ticket.js";
import {
  buildProgressStatusDocument,
  type ProgressStatusDocument,
} from "../session-plan/progress-status-document.js";
import { remoteCallerVerified } from "../shared/remote-caller-token.js";
import type { SessionRow } from "../shared/types.js";
import { readSessionWorkPhase, type WorkPhaseView } from "../work/session-work-phase.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:a31b46d4 */
import augurContract_938ce5de from './remote-caller-access.contract.js'; /* augur-inject:contract-predicate:68595cc9 */
import augurContract_3e86a263 from './remote-instruction-input.contract.js'; /* augur-inject:contract-predicate:b8cb977f */
import augurContract_54c7e212 from './remote-progress-view.contract.js'; /* augur-inject:contract-predicate:cf774ffb */

export { OWNER_ENTRY_REMOTE_MCP };

/** `owner_entry_receipts` 上でリモート MCP 指示口が使う endpoint 名 (ウィジェット入口と分離)。 */
export const REMOTE_OWNER_ENTRY_INSTRUCTION_RECEIPT_ENDPOINT = "remote-owner-entry:instructions" as const;

const CONTROL_CHAR_PATTERN = /[\u0000-\u001F\u007F]/;

const RemoteInstructionBodySchema = z.object({
  request_id: z
    .string()
    .trim()
    .min(1)
    .max(128)
    .refine((value) => !CONTROL_CHAR_PATTERN.test(value), "request_id must not contain control characters"),
  project: z
    .string()
    .trim()
    .min(1)
    .max(128)
    .refine((value) => !CONTROL_CHAR_PATTERN.test(value), "project must not contain control characters"),
  title: z.string().trim().min(1).max(400).nullable().optional(),
  text: z.string().trim().min(1).max(32_000),
  task_reference: z
    .string()
    .trim()
    .min(1)
    .max(256)
    .refine((value) => !CONTROL_CHAR_PATTERN.test(value), "task_reference must not contain control characters")
    .nullable()
    .optional(),
  stages: z.unknown().optional(),
  commander: z.unknown().optional(),
  target: z.unknown().optional(),
  note: z.string().trim().max(4_000).nullable().optional(),
  issuer: z
    .string()
    .trim()
    .min(1)
    .max(64)
    .refine((value) => !CONTROL_CHAR_PATTERN.test(value), "issuer must not contain control characters")
    .nullable()
    .optional(),
}).strict();

export interface RemoteCallerAccessInput {
  readonly directLoopback: boolean;
  readonly presentedToken: string | null | undefined;
  readonly configuredToken: string | null | undefined;
}

export type RemoteCallerAccessDecision =
  | { readonly ok: true }
  | {
      readonly ok: false;
      readonly status: 401 | 403;
      readonly error:
        | "loopback_required"
        | "remote_caller_token_not_configured"
        | "remote_caller_token_required"
        | "remote_caller_token_mismatch";
    };

/**
 * リモート MCP 向け口のアクセス判定 (純関数)。
 * - loopback 直接接続以外: 403 `loopback_required`
 * - トークン未設定 (fail-closed): 403 `remote_caller_token_not_configured`
 * - ヘッダー欠落・空白のみ: 401 `remote_caller_token_required`
 * - 不一致: 403 `remote_caller_token_mismatch`
 */
export function evaluateRemoteCallerAccess(
  input: RemoteCallerAccessInput,
): RemoteCallerAccessDecision {
  if (!input.directLoopback) {
    return { ok: false, status: 403, error: "loopback_required" };
  }
  if (!input.configuredToken) {
    return { ok: false, status: 403, error: "remote_caller_token_not_configured" };
  }
  const presented = input.presentedToken?.trim() ?? "";
  if (!presented) {
    return { ok: false, status: 401, error: "remote_caller_token_required" };
  }
  if (!remoteCallerVerified(presented, input.configuredToken)) {
    return { ok: false, status: 403, error: "remote_caller_token_mismatch" };
  }
  return { ok: true };
}
// @ts-expect-error augur-inject
evaluateRemoteCallerAccess = contract(evaluateRemoteCallerAccess, { ...augurContract_938ce5de, contractId: 'remote-owner-entry-C-2502', mode: 'observe', sample: 1, where: 'src/remote-owner-entry/policy.ts:116', rule: 'contract-wrap', id: '938ce5de' }); /* augur-inject:contract-wrap:938ce5de */

export interface NormalizedRemoteInstructionInput {
  readonly requestId: string;
  readonly sourceKey: string;
  readonly project: string;
  readonly title: string;
  readonly text: string;
  readonly taskReference: string | null;
  readonly stages: readonly LaunchStage[];
  readonly commander: LaunchCommander;
  readonly target: LaunchTarget;
  readonly note: string | null;
  readonly issuer: string | null;
  readonly issuedBy: string;
}

export type ParsedRemoteInstructionInput =
  | { readonly ok: true; readonly value: NormalizedRemoteInstructionInput }
  | { readonly ok: false; readonly error: string; readonly message: string };

/**
 * `POST /v1/remote-owner-entry/instructions` の入力を検証・正規化する (純関数)。
 * 省略時は `stages = ["design", "implement", "refute"]`・`commander = "claude"`・`target = "hq-pc"`。
 */
export function parseRemoteInstructionInput(raw: unknown): ParsedRemoteInstructionInput {
  const parsed = RemoteInstructionBodySchema.safeParse(raw);
  if (!parsed.success) {
    return {
      ok: false,
      error: "invalid_remote_owner_entry_instruction",
      message: parsed.error.message,
    };
  }
  const data = parsed.data;
  let stages: readonly LaunchStage[];
  let commander: LaunchCommander;
  let target: LaunchTarget;
  try {
    stages = data.stages === undefined ? DEFAULT_LAUNCH_STAGES : validateStages(data.stages);
    commander = data.commander === undefined ? "claude" : validateCommander(data.commander);
    target = data.target === undefined ? DEFAULT_LAUNCH_TARGET : validateTarget(data.target);
  } catch (err) {
    if (err instanceof InvalidLaunchProposalInputError) {
      return { ok: false, error: err.code, message: err.message };
    }
    throw err;
  }

  const note = data.note && data.note.length > 0 ? data.note : null;
  const issuer = data.issuer ?? null;
  const title = data.title ?? deriveInstructionTitle(data.text);
  const issuedBy = issuer ? `owner:${issuer}` : "owner";

  return {
    ok: true,
    value: {
      requestId: data.request_id,
      sourceKey: `remote-owner-entry:instruction:${data.request_id}`,
      project: data.project,
      title,
      text: data.text,
      taskReference: data.task_reference ?? null,
      stages,
      commander,
      target,
      note,
      issuer,
      issuedBy,
    },
  };
}
// @ts-expect-error augur-inject
parseRemoteInstructionInput = contract(parseRemoteInstructionInput, { ...augurContract_3e86a263, contractId: 'remote-owner-entry-C-2503', mode: 'observe', sample: 1, where: 'src/remote-owner-entry/policy.ts:158', rule: 'contract-wrap', id: '3e86a263' }); /* augur-inject:contract-wrap:3e86a263 */

export interface RemoteSessionProgressView {
  readonly session_id: string;
  readonly status: SessionRow["status"];
  readonly provider: SessionRow["provider"];
  readonly branch: string | null;
  readonly target_project: string | null;
  readonly current_task: string | null;
  readonly started_at: number;
  readonly last_seen_at: number;
  readonly ended_at: number | null;
  readonly launch_origin: string | null;
  readonly owner_entry: string | null;
  readonly owner_ticket_id: string | null;
  readonly launch_proposal_id: string | null;
  readonly work_phase: WorkPhaseView;
  readonly plan: ProgressStatusDocument["plan"];
  readonly progress_status: ProgressStatusDocument;
}

export interface RemoteProposalProgressView {
  readonly proposal: LaunchProposal;
  readonly session: RemoteSessionProgressView | null;
}

export type RemoteProposalStateCounts = Readonly<
  { total: number } & Record<LaunchProposalState, number>
>;

function parseMetadataObject(raw: string | null): Record<string, unknown> | null {
  if (!raw) return null;
  try {
    const parsed = JSON.parse(raw) as unknown;
    if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) return null;
    return parsed as Record<string, unknown>;
  } catch {
    return null;
  }
}

function readMetadataString(metadata: Record<string, unknown> | null, key: string): string | null {
  if (!metadata) return null;
  const value = metadata[key];
  return typeof value === "string" && value.trim() ? value.trim() : null;
}

/** 起動したセッションの読み取り専用進捗ビューを組み立てる (秘密・生の metadata 全量は露出しない)。 */
export function projectRemoteSessionProgress(
  session: SessionRow | null | undefined,
): RemoteSessionProgressView | null {
  if (!session) return null;
  const metadata = parseMetadataObject(session.metadata);
  const workPhase = readSessionWorkPhase(session);
  const progressStatus = buildProgressStatusDocument(metadata, workPhase);
  return {
    session_id: session.id,
    status: session.status,
    provider: session.provider,
    branch: session.branch,
    target_project: session.target_project ?? null,
    current_task: session.current_task,
    started_at: session.started_at,
    last_seen_at: session.last_seen_at,
    ended_at: session.ended_at,
    launch_origin: readMetadataString(metadata, LAUNCH_ORIGIN_METADATA_KEY),
    owner_entry: readMetadataString(metadata, OWNER_ENTRY_METADATA_KEY),
    owner_ticket_id: readMetadataString(metadata, OWNER_TICKET_ID_METADATA_KEY),
    launch_proposal_id: readMetadataString(metadata, LAUNCH_PROPOSAL_ID_METADATA_KEY),
    work_phase: workPhase,
    plan: progressStatus.plan,
    progress_status: progressStatus,
  };
}

/** 提案と起動セッションの進み具合を 1 つの読み取り専用ビューへ投影する (純関数)。 */
export function projectRemoteProposalProgress(
  proposal: LaunchProposal,
  session: SessionRow | null | undefined,
): RemoteProposalProgressView {
  return {
    proposal,
    session: projectRemoteSessionProgress(session),
  };
}
// @ts-expect-error augur-inject
projectRemoteProposalProgress = contract(projectRemoteProposalProgress, { ...augurContract_54c7e212, contractId: 'remote-owner-entry-C-2504', mode: 'observe', sample: 1, where: 'src/remote-owner-entry/policy.ts:280', rule: 'contract-wrap', id: '54c7e212' }); /* augur-inject:contract-wrap:54c7e212 */

/** 提案一覧の状態別件数を集計する (純関数)。 */
export function summarizeProposalStates(
  proposals: readonly Pick<LaunchProposal, "state">[],
): RemoteProposalStateCounts {
  const counts: Record<LaunchProposalState, number> = {
    pending: 0,
    site_pending: 0,
    approved: 0,
    launched: 0,
    launch_failed: 0,
    dismissed: 0,
    expired: 0,
  };
  for (const proposal of proposals) {
    if ((LAUNCH_PROPOSAL_STATES as readonly string[]).includes(proposal.state)) {
      counts[proposal.state] += 1;
    }
  }
  return {
    total: proposals.length,
    ...counts,
  };
}
