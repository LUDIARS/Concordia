/**
 * 起動の提案 (launch_proposals) のドメイン型・エラー・純関数。
 *
 * - 種類 (`owner-task` / `kaizen-fix` / `agent-request`)・状態・工程・司令塔・実行先の検証。
 * - 工程 0 個・未知の工程名は InvalidLaunchProposalInputError (HTTP 400) で明示的に拒否する (CC-UL-INV-15)。
 * - 実行時の状態遷移判定 (`decideProposalRunTransition`) と起動結果の分類 (`classifyLaunchOutcome`)。
 * - 提案の種類から本人の券の入口種別 (`web-instruction` / `card-approval`) を決定する。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import type { OwnerTicketEvidence, OwnerTicketIssuedVia } from "../personal-contract/owner-ticket.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:7485d8ef */
import augurContract_7f370a75 from './validate-stages.contract.js'; /* augur-inject:contract-predicate:06dc5161 */
import augurContract_db917d7d from './run-transition.contract.js'; /* augur-inject:contract-predicate:cc7f91d4 */
import augurContract_dd69bc26 from './launch-outcome.contract.js'; /* augur-inject:contract-predicate:d82d1616 */
import augurContract_bf394286 from './issued-via.contract.js'; /* augur-inject:contract-predicate:f98376d4 */

export const LAUNCH_PROPOSAL_KINDS = ["owner-task", "kaizen-fix", "agent-request"] as const;
export type LaunchProposalKind = (typeof LAUNCH_PROPOSAL_KINDS)[number];

export const LAUNCH_PROPOSAL_STATES = [
  "pending",
  "site_pending",
  "approved",
  "launched",
  "launch_failed",
  "dismissed",
  "expired",
] as const;
export type LaunchProposalState = (typeof LAUNCH_PROPOSAL_STATES)[number];

export const LAUNCH_STAGES = ["design", "implement", "refute"] as const;
export type LaunchStage = (typeof LAUNCH_STAGES)[number];

export const DEFAULT_LAUNCH_STAGES: readonly LaunchStage[] = ["design", "implement", "refute"];

export const LAUNCH_COMMANDERS = ["claude", "neon"] as const;
export type LaunchCommander = (typeof LAUNCH_COMMANDERS)[number];

export const LOCAL_LAUNCH_TARGET = "hq-pc" as const;
export type LocalLaunchTarget = typeof LOCAL_LAUNCH_TARGET;
export type SiteLaunchTarget = `site:${string}`;
export const LAUNCH_TARGETS = [LOCAL_LAUNCH_TARGET] as const;
export type LaunchTarget = LocalLaunchTarget | SiteLaunchTarget;
export const DEFAULT_LAUNCH_TARGET: LaunchTarget = LOCAL_LAUNCH_TARGET;

const SITE_LAUNCH_TARGET_PATTERN = /^site:([a-z0-9][a-z0-9-]{1,63})$/;

/** 提案の既定有効期限 (7 日)。設定 `launch_proposals.expire_days` で変更可能。 */
export const DEFAULT_PROPOSAL_EXPIRE_DAYS = 7;
export const MIN_PROPOSAL_EXPIRE_DAYS = 1;
export const MAX_PROPOSAL_EXPIRE_DAYS = 90;
export const DAY_MS = 24 * 60 * 60 * 1000;

/** 起動したセッションの metadata に提案 ID を残す保護キー。HTTP からの自己書き込みは禁止。 */
export const LAUNCH_PROPOSAL_ID_METADATA_KEY = "launch_proposal_id";
export const LAUNCH_PROPOSAL_ID_PREFIX = "lp_";
export const LAUNCH_PROPOSAL_UNAVAILABLE_ERROR = "launch_proposal_unavailable";

/** DB 設定キー (src/config/settings/definitions/session.ts に登録)。 */
export const LAUNCH_PROPOSALS_EXPIRE_DAYS_DB_KEY = "admin.launch_proposals_expire_days";

const CONTROL_CHAR_PATTERN = /[\u0000-\u001F\u007F]/;
const MAX_SHORT_FIELD_LENGTH = 256;
const MAX_TITLE_LENGTH = 400;
const MAX_BODY_LENGTH = 32_000;
const MAX_NOTE_LENGTH = 4_000;
const MAX_REASON_LENGTH = 1_000;

export interface LaunchProposal {
  readonly id: string;
  readonly kind: LaunchProposalKind;
  readonly source_key: string;
  readonly project: string | null;
  readonly title: string;
  readonly body: string;
  readonly task_reference: string | null;
  readonly preferred_target: string | null;
  readonly origin_ref: string | null;
  readonly issuer: string | null;
  readonly state: LaunchProposalState;
  readonly selected_stages: readonly LaunchStage[] | null;
  readonly selected_commander: LaunchCommander | null;
  readonly selected_target: LaunchTarget | null;
  readonly run_note: string | null;
  readonly ticket_id: string | null;
  readonly launched_session_id: string | null;
  readonly launch_error: string | null;
  readonly dismiss_reason: string | null;
  readonly target_site_id: string | null;
  readonly site_proposal_id: string | null;
  readonly hq_proposal_id: string | null;
  readonly created_at: number;
  readonly updated_at: number;
  readonly expires_at: number;
}

export interface CreateLaunchProposalInput {
  readonly kind: LaunchProposalKind;
  readonly sourceKey: string;
  readonly project?: string | null;
  readonly title: string;
  readonly body: string;
  readonly taskReference?: string | null;
  readonly preferredTarget?: string | null;
  readonly originRef?: string | null;
  readonly issuer?: string | null;
  readonly hqProposalId?: string | null;
  readonly suggestedStages?: readonly LaunchStage[] | null;
  readonly suggestedCommander?: LaunchCommander | null;
  readonly initialNote?: string | null;
  readonly nowMs?: number;
  readonly expiresAt?: number;
}

export interface NormalizedCreateLaunchProposalInput {
  readonly kind: LaunchProposalKind;
  readonly sourceKey: string;
  readonly project: string | null;
  readonly title: string;
  readonly body: string;
  readonly taskReference: string | null;
  readonly preferredTarget: string | null;
  readonly originRef: string | null;
  readonly issuer: string | null;
  readonly hqProposalId: string | null;
  readonly suggestedStages: readonly LaunchStage[] | null;
  readonly suggestedCommander: LaunchCommander | null;
  readonly initialNote: string | null;
  readonly nowMs: number;
  readonly expiresAt: number;
}

export interface RunLaunchProposalInput {
  readonly stages?: unknown;
  readonly commander: unknown;
  readonly target?: unknown;
  readonly note?: unknown;
  readonly requestId?: unknown;
  readonly issuedBy?: string;
  readonly issuedVia?: OwnerTicketIssuedVia;
  readonly evidence?: OwnerTicketEvidence;
  readonly ownerEntry?: string | null;
  readonly nowMs?: number;
}

export interface NormalizedRunLaunchProposalInput {
  readonly stages: readonly LaunchStage[];
  readonly commander: LaunchCommander;
  readonly target: LaunchTarget;
  readonly note: string | null;
  readonly requestId: string | null;
  readonly issuedBy: string;
  readonly issuedVia?: OwnerTicketIssuedVia;
  readonly evidence: OwnerTicketEvidence;
  readonly ownerEntry: string | null;
  readonly nowMs?: number;
}

export interface ListLaunchProposalsOptions {
  readonly state?: LaunchProposalState;
  readonly kind?: LaunchProposalKind;
  readonly limit?: number;
  readonly offset?: number;
}

export type ProposalRunTransitionDecision =
  | { readonly action: "approve_and_launch" }
  | { readonly action: "replay" }
  | { readonly action: "conflict"; readonly state: LaunchProposalState };

export type LaunchOutcomeClassification =
  | { readonly nextState: "launched"; readonly error: null }
  | { readonly nextState: "launch_failed"; readonly error: string };

export class InvalidLaunchProposalInputError extends Error {
  readonly code = "invalid_launch_proposal_input";

  constructor(message: string) {
    super(message);
    this.name = "InvalidLaunchProposalInputError";
  }
}

export class LaunchProposalNotFoundError extends Error {
  readonly code = "launch_proposal_not_found";
  readonly proposalId: string;

  constructor(proposalId: string) {
    super(`launch proposal not found: ${proposalId}`);
    this.name = "LaunchProposalNotFoundError";
    this.proposalId = proposalId;
  }
}

export class LaunchProposalStateConflictError extends Error {
  readonly code = "launch_proposal_state_conflict";
  readonly proposalId: string;
  readonly currentState: LaunchProposalState;

  constructor(proposalId: string, currentState: LaunchProposalState, message?: string) {
    super(message ?? `launch proposal ${proposalId} is in state ${currentState}`);
    this.name = "LaunchProposalStateConflictError";
    this.proposalId = proposalId;
    this.currentState = currentState;
  }
}

export class LaunchProposalUnavailableError extends Error {
  readonly code = LAUNCH_PROPOSAL_UNAVAILABLE_ERROR;

  constructor(message = "launch proposal store is unavailable", options?: { cause?: unknown }) {
    super(message, options);
    this.name = "LaunchProposalUnavailableError";
  }
}

export class LaunchProposalSiteTargetUnavailableError extends Error {
  readonly code = "launch_proposal_site_target_unavailable";
  readonly siteId: string;
  readonly reason: string;

  constructor(siteId: string, reason: string, message?: string) {
    super(message ?? `site target ${siteId} is unavailable (${reason})`);
    this.name = "LaunchProposalSiteTargetUnavailableError";
    this.siteId = siteId;
    this.reason = reason;
  }
}

export function isLaunchProposalKind(value: unknown): value is LaunchProposalKind {
  return typeof value === "string" && (LAUNCH_PROPOSAL_KINDS as readonly string[]).includes(value);
}

export function isLaunchProposalState(value: unknown): value is LaunchProposalState {
  return typeof value === "string" && (LAUNCH_PROPOSAL_STATES as readonly string[]).includes(value);
}

export function isLaunchStage(value: unknown): value is LaunchStage {
  return typeof value === "string" && (LAUNCH_STAGES as readonly string[]).includes(value);
}

export function isLaunchCommander(value: unknown): value is LaunchCommander {
  return typeof value === "string" && (LAUNCH_COMMANDERS as readonly string[]).includes(value);
}

export function parseSiteLaunchTarget(value: string): string | null {
  const match = SITE_LAUNCH_TARGET_PATTERN.exec(value);
  return match ? match[1]! : null;
}

export function isLaunchTarget(value: unknown): value is LaunchTarget {
  if (typeof value !== "string") return false;
  return value === LOCAL_LAUNCH_TARGET || SITE_LAUNCH_TARGET_PATTERN.test(value);
}

/**
 * 工程の配列を検証し、正規順 (`design` → `implement` → `refute`) で重複除去して返す。
 * 工程 0 個・配列以外・未知の工程名は InvalidLaunchProposalInputError (HTTP 400) で断る (CC-UL-INV-15)。
 */
export function validateStages(raw: unknown): readonly LaunchStage[] {
  if (!Array.isArray(raw)) {
    throw new InvalidLaunchProposalInputError("stages must be an array of stage names");
  }
  if (raw.length === 0) {
    throw new InvalidLaunchProposalInputError("at least one stage (design, implement, refute) is required");
  }
  const picked = new Set<LaunchStage>();
  for (const entry of raw) {
    if (!isLaunchStage(entry)) {
      throw new InvalidLaunchProposalInputError(`unknown launch stage: ${String(entry)}`);
    }
    picked.add(entry);
  }
  return LAUNCH_STAGES.filter((stage) => picked.has(stage));
}
// @ts-expect-error augur-inject
validateStages = contract(validateStages, { ...augurContract_7f370a75, contractId: 'launch-proposals-C-2101', mode: 'observe', sample: 1, where: 'src/launch-proposals/proposal-domain.ts:217', rule: 'contract-wrap', id: '7f370a75' }); /* augur-inject:contract-wrap:7f370a75 */

export function validateCommander(raw: unknown): LaunchCommander {
  if (!isLaunchCommander(raw)) {
    throw new InvalidLaunchProposalInputError(`unknown commander: ${String(raw)} (expected claude or neon)`);
  }
  return raw;
}

export function validateTarget(raw: unknown): LaunchTarget {
  if (raw === undefined || raw === null || raw === "") {
    return DEFAULT_LAUNCH_TARGET;
  }
  if (!isLaunchTarget(raw)) {
    throw new InvalidLaunchProposalInputError(
      `unsupported launch target: ${String(raw)} (expected hq-pc or site:<site_id>)`,
    );
  }
  return raw;
}

/**
 * 提案の種類から本人の券の入口種別を決める。
 * - `owner-task` (持ち主が登録したタスク) → `web-instruction`
 * - `kaizen-fix` / `agent-request` (承認が必要な提案) → `card-approval`
 */
export function issuedViaForProposalKind(kind: LaunchProposalKind): OwnerTicketIssuedVia {
  switch (kind) {
    case "owner-task":
      return "web-instruction";
    case "kaizen-fix":
    case "agent-request":
      return "card-approval";
  }
}
// @ts-expect-error augur-inject
issuedViaForProposalKind = contract(issuedViaForProposalKind, { ...augurContract_bf394286, contractId: 'launch-proposals-C-2105', mode: 'observe', sample: 1, where: 'src/launch-proposals/proposal-domain.ts:256', rule: 'contract-wrap', id: 'bf394286' }); /* augur-inject:contract-wrap:bf394286 */

/** 提案の種類から管制カードの出所種別 (`source_kind`) を決める。 */
export function cardSourceKindForProposalKind(
  kind: LaunchProposalKind,
): "owner-task" | "kaizen-proposal" | "agent-proposal" {
  switch (kind) {
    case "owner-task":
      return "owner-task";
    case "kaizen-fix":
      return "kaizen-proposal";
    case "agent-request":
      return "agent-proposal";
  }
}

/**
 * 実行 (`run`) を受けたときの現在状態からの遷移判定 (純関数)。
 * - `approved` / `launched`: 再起動せず最初の結果を返す (`replay`)。
 * - `dismissed` / `expired`: 実行できない (`conflict`)。
 * - `pending` / `launch_failed`: 承認・券発行・起動へ進む (`approve_and_launch`)。
 */
export function decideProposalRunTransition(
  current: Pick<LaunchProposal, "state">,
): ProposalRunTransitionDecision {
  switch (current.state) {
    case "approved":
    case "launched":
      return { action: "replay" };
    case "dismissed":
    case "expired":
    case "site_pending":
      return { action: "conflict", state: current.state };
    case "pending":
    case "launch_failed":
      return { action: "approve_and_launch" };
  }
}
// @ts-expect-error augur-inject
decideProposalRunTransition = contract(decideProposalRunTransition, { ...augurContract_db917d7d, contractId: 'launch-proposals-C-2103', mode: 'observe', sample: 1, where: 'src/launch-proposals/proposal-domain.ts:286', rule: 'contract-wrap', id: 'db917d7d' }); /* augur-inject:contract-wrap:db917d7d */

/**
 * 起動ポートの結果から提案の次状態とエラー理由を決定する (純関数)。
 * 起動失敗時は必ず `launch_failed` と非空の理由を返し、黙って `pending` に戻さない。
 */
export function classifyLaunchOutcome(
  launchResult: { readonly ok: boolean; readonly error?: string | null },
): LaunchOutcomeClassification {
  if (launchResult.ok) {
    return { nextState: "launched", error: null };
  }
  const reason = typeof launchResult.error === "string" && launchResult.error.trim()
    ? launchResult.error.trim().slice(0, MAX_REASON_LENGTH)
    : "commander launch failed";
  return { nextState: "launch_failed", error: reason };
}
// @ts-expect-error augur-inject
classifyLaunchOutcome = contract(classifyLaunchOutcome, { ...augurContract_dd69bc26, contractId: 'launch-proposals-C-2104', mode: 'observe', sample: 1, where: 'src/launch-proposals/proposal-domain.ts:306', rule: 'contract-wrap', id: 'dd69bc26' }); /* augur-inject:contract-wrap:dd69bc26 */

export function normalizeExpireDays(raw: unknown): number {
  const num = typeof raw === "number" ? raw : typeof raw === "string" ? Number.parseInt(raw.trim(), 10) : NaN;
  if (!Number.isFinite(num) || !Number.isInteger(num)) return DEFAULT_PROPOSAL_EXPIRE_DAYS;
  if (num < MIN_PROPOSAL_EXPIRE_DAYS || num > MAX_PROPOSAL_EXPIRE_DAYS) return DEFAULT_PROPOSAL_EXPIRE_DAYS;
  return num;
}

function normalizeRequiredShort(name: string, value: unknown, maxLen = MAX_SHORT_FIELD_LENGTH): string {
  if (typeof value !== "string") {
    throw new InvalidLaunchProposalInputError(`${name} must be a non-empty string`);
  }
  const trimmed = value.trim();
  if (!trimmed || trimmed.length > maxLen || CONTROL_CHAR_PATTERN.test(trimmed)) {
    throw new InvalidLaunchProposalInputError(`${name} is invalid`);
  }
  return trimmed;
}

function normalizeOptionalShort(name: string, value: unknown, maxLen = MAX_SHORT_FIELD_LENGTH): string | null {
  if (value === undefined || value === null) return null;
  if (typeof value !== "string") {
    throw new InvalidLaunchProposalInputError(`${name} must be a string or null`);
  }
  const trimmed = value.trim();
  if (!trimmed) return null;
  if (trimmed.length > maxLen || CONTROL_CHAR_PATTERN.test(trimmed)) {
    throw new InvalidLaunchProposalInputError(`${name} is invalid`);
  }
  return trimmed;
}

function normalizeRequiredText(name: string, value: unknown, maxLen: number): string {
  if (typeof value !== "string") {
    throw new InvalidLaunchProposalInputError(`${name} must be a non-empty string`);
  }
  const trimmed = value.trim();
  if (!trimmed || trimmed.length > maxLen) {
    throw new InvalidLaunchProposalInputError(`${name} is invalid`);
  }
  return trimmed;
}

export function normalizeOptionalText(name: string, value: unknown, maxLen: number): string | null {
  if (value === undefined || value === null) return null;
  if (typeof value !== "string") {
    throw new InvalidLaunchProposalInputError(`${name} must be a string`);
  }
  const trimmed = value.trim();
  if (!trimmed) return null;
  if (trimmed.length > maxLen) {
    throw new InvalidLaunchProposalInputError(`${name} exceeds max length (${maxLen})`);
  }
  return trimmed;
}

export function normalizeDismissReason(value: unknown): string | null {
  return normalizeOptionalText("reason", value, MAX_REASON_LENGTH);
}

export function normalizeCreateProposalInput(
  input: CreateLaunchProposalInput,
  defaultNowMs: number,
  expireDays = DEFAULT_PROPOSAL_EXPIRE_DAYS,
): NormalizedCreateLaunchProposalInput {
  if (!isLaunchProposalKind(input.kind)) {
    throw new InvalidLaunchProposalInputError(`unsupported proposal kind: ${String(input.kind)}`);
  }
  const sourceKey = normalizeRequiredShort("sourceKey", input.sourceKey);
  const title = normalizeRequiredText("title", input.title, MAX_TITLE_LENGTH);
  const body = normalizeRequiredText("body", input.body, MAX_BODY_LENGTH);
  const project = normalizeOptionalShort("project", input.project);
  const taskReference = normalizeOptionalShort("taskReference", input.taskReference);
  const preferredTarget = normalizeOptionalShort("preferredTarget", input.preferredTarget);
  const originRef = normalizeOptionalShort("originRef", input.originRef);
  const issuer = normalizeOptionalShort("issuer", input.issuer);
  const hqProposalId = normalizeOptionalShort("hqProposalId", input.hqProposalId);
  const suggestedStages = input.suggestedStages && input.suggestedStages.length > 0
    ? validateStages(input.suggestedStages)
    : null;
  const suggestedCommander = input.suggestedCommander !== undefined && input.suggestedCommander !== null
    ? validateCommander(input.suggestedCommander)
    : null;
  const initialNote = normalizeOptionalText("initialNote", input.initialNote, MAX_NOTE_LENGTH);

  const nowMs = input.nowMs !== undefined ? Math.floor(input.nowMs) : Math.floor(defaultNowMs);
  if (!Number.isFinite(nowMs) || nowMs <= 0) {
    throw new InvalidLaunchProposalInputError("nowMs must be a positive finite number");
  }
  const effectiveExpireDays = normalizeExpireDays(expireDays);
  const expiresAt = input.expiresAt !== undefined
    ? Math.floor(input.expiresAt)
    : nowMs + effectiveExpireDays * DAY_MS;
  if (!Number.isFinite(expiresAt) || expiresAt <= nowMs) {
    throw new InvalidLaunchProposalInputError("expiresAt must be greater than nowMs");
  }

  return {
    kind: input.kind,
    sourceKey,
    project,
    title,
    body,
    taskReference,
    preferredTarget,
    originRef,
    issuer,
    hqProposalId,
    suggestedStages,
    suggestedCommander,
    initialNote,
    nowMs,
    expiresAt,
  };
}

export function normalizeRunInput(input: RunLaunchProposalInput): NormalizedRunLaunchProposalInput {
  const stages = input.stages === undefined ? DEFAULT_LAUNCH_STAGES : validateStages(input.stages);
  const commander = validateCommander(input.commander);
  const target = validateTarget(input.target);
  const note = normalizeOptionalText("note", input.note, MAX_NOTE_LENGTH);
  const requestId = normalizeOptionalShort("requestId", input.requestId);
  const issuedBy = normalizeRequiredShort("issuedBy", input.issuedBy ?? "owner");
  const evidence: OwnerTicketEvidence = input.evidence ?? "admin-token";
  const ownerEntry = normalizeOptionalShort("ownerEntry", input.ownerEntry);
  let nowMs: number | undefined;
  if (input.nowMs !== undefined) {
    if (typeof input.nowMs !== "number" || !Number.isFinite(input.nowMs) || input.nowMs <= 0) {
      throw new InvalidLaunchProposalInputError("nowMs must be a positive finite number");
    }
    nowMs = Math.floor(input.nowMs);
  }
  return {
    stages,
    commander,
    target,
    note,
    requestId,
    issuedBy,
    ...(input.issuedVia !== undefined ? { issuedVia: input.issuedVia } : {}),
    evidence,
    ownerEntry,
    ...(nowMs !== undefined ? { nowMs } : {}),
  };
}

export function parseSelectedStagesJson(raw: string | null): readonly LaunchStage[] | null {
  if (!raw) return null;
  try {
    const parsed = JSON.parse(raw) as unknown;
    if (!Array.isArray(parsed)) return null;
    const valid = parsed.filter((item): item is LaunchStage => isLaunchStage(item));
    return valid.length > 0 ? valid : null;
  } catch {
    return null;
  }
}
