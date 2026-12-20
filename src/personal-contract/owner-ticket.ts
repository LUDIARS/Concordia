import { contract } from './ontime-runtime.js'; /* augur-inject:import:9269cda1 */
import augurContract_36247be5 from './remote-instruction-ticket.contract.js'; /* augur-inject:contract-predicate:1f3d0e23 */
/**
 * 本人の券 (owner_tickets) のドメイン型・エラー・純関数。
 *
 * 本人の指示 1 件につき 1 枚、Concordia の中だけで作って使う使い捨ての記録。
 * 外へ渡す値 (トークン・ハッシュ・期限・失効) は持たない (CC-UL-INV-05)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

export const OWNER_TICKET_ISSUED_VIA = [
  "web-instruction",
  "widget-instruction",
  "remote-instruction",
  "card-approval",
] as const;

export type OwnerTicketIssuedVia = (typeof OWNER_TICKET_ISSUED_VIA)[number];

export const OWNER_TICKET_EVIDENCES = [
  "admin-token",
  "widget-caller+owner-device",
  "remote-caller-token",
] as const;

export type OwnerTicketEvidence = (typeof OWNER_TICKET_EVIDENCES)[number];

/** 起動したセッションの metadata に券の ID を残す保護キー。HTTP API からの自己書き込みは禁止。 */
export const OWNER_TICKET_ID_METADATA_KEY = "owner_ticket_id";

/** 券の保存先を読めない・書けないときに返す固定エラーコード (CC-UL-INV-10)。 */
export const OWNER_TICKET_UNAVAILABLE_ERROR = "owner_ticket_unavailable";

/** 券 ID の接頭辞。Concordia 内部の記録 ID であり、外へ渡す秘密トークンではない。 */
export const OWNER_TICKET_ID_PREFIX = "ot_";

const OWNER_TICKET_ID_PATTERN = /^ot_[A-Za-z0-9_-]{8,120}$/;
const CONTROL_CHAR_PATTERN = /[\u0000-\u001F\u007F]/;
const MAX_FIELD_LENGTH = 256;

export interface OwnerTicket {
  readonly id: string;
  readonly issued_at: number;
  readonly issued_via: OwnerTicketIssuedVia;
  readonly evidence: OwnerTicketEvidence;
  readonly issued_by: string;
  readonly proposal_id: string;
  readonly request_id: string;
  readonly project: string | null;
  readonly consumed_at: number;
  readonly launched_session_id: string | null;
}

export interface IssueOwnerTicketInput {
  readonly issuedVia: OwnerTicketIssuedVia;
  readonly evidence: OwnerTicketEvidence;
  readonly issuedBy: string;
  readonly proposalId: string;
  readonly requestId: string;
  readonly project?: string | null;
  readonly nowMs?: number;
}

export interface NormalizedIssueOwnerTicketInput {
  readonly issuedVia: OwnerTicketIssuedVia;
  readonly evidence: OwnerTicketEvidence;
  readonly issuedBy: string;
  readonly proposalId: string;
  readonly requestId: string;
  readonly project: string | null;
  readonly nowMs?: number;
}

export interface ListOwnerTicketsOptions {
  readonly limit?: number;
  readonly offset?: number;
  readonly proposalId?: string;
}

export class OwnerTicketUnavailableError extends Error {
  readonly code = OWNER_TICKET_UNAVAILABLE_ERROR;

  constructor(message = "owner ticket store is unavailable", options?: { cause?: unknown }) {
    super(message, options);
    this.name = "OwnerTicketUnavailableError";
  }
}

export class OwnerTicketNotFoundError extends Error {
  readonly code = "owner_ticket_not_found";
  readonly ticketId: string;

  constructor(ticketId: string) {
    super(`owner ticket not found: ${ticketId}`);
    this.name = "OwnerTicketNotFoundError";
    this.ticketId = ticketId;
  }
}

export class InvalidOwnerTicketInputError extends Error {
  readonly code = "invalid_owner_ticket_input";

  constructor(message: string) {
    super(message);
    this.name = "InvalidOwnerTicketInputError";
  }
}

export function isOwnerTicketIssuedVia(value: unknown): value is OwnerTicketIssuedVia {
  return typeof value === "string" && (OWNER_TICKET_ISSUED_VIA as readonly string[]).includes(value);
}

export function isOwnerTicketEvidence(value: unknown): value is OwnerTicketEvidence {
  return typeof value === "string" && (OWNER_TICKET_EVIDENCES as readonly string[]).includes(value);
}

/**
 * 入口の種類 (`issuedVia`) に対して許可される本人の証拠 (`evidence`) かを判定する。
 * - web-instruction / card-approval: admin-token のみ
 * - widget-instruction: widget-caller+owner-device のみ
 * - remote-instruction: remote-caller-token のみ
 */
export function evidenceAllowedForIssuedVia(
  issuedVia: OwnerTicketIssuedVia,
  evidence: OwnerTicketEvidence,
): boolean {
  switch (issuedVia) {
    case "web-instruction":
    case "card-approval":
      return evidence === "admin-token";
    case "widget-instruction":
      return evidence === "widget-caller+owner-device";
    case "remote-instruction":
      return evidence === "remote-caller-token";
  }
}
// @ts-expect-error augur-inject
evidenceAllowedForIssuedVia = contract(evidenceAllowedForIssuedVia, { ...augurContract_36247be5, contractId: 'remote-owner-entry-C-2501', mode: 'observe', sample: 1, where: 'src/personal-contract/owner-ticket.ts:122', rule: 'contract-wrap', id: '36247be5' }); /* augur-inject:contract-wrap:36247be5 */

/** 券 ID の形式検証。空文字・空白・不正な形式は false。 */
export function isValidOwnerTicketId(value: unknown): value is string {
  return typeof value === "string" && OWNER_TICKET_ID_PATTERN.test(value);
}

function normalizeRequiredField(name: string, value: unknown): string {
  if (typeof value !== "string") {
    throw new InvalidOwnerTicketInputError(`${name} must be a non-empty string`);
  }
  const trimmed = value.trim();
  if (!trimmed || trimmed.length > MAX_FIELD_LENGTH || CONTROL_CHAR_PATTERN.test(trimmed)) {
    throw new InvalidOwnerTicketInputError(`${name} is invalid`);
  }
  return trimmed;
}

function normalizeOptionalProject(value: unknown): string | null {
  if (value === undefined || value === null) return null;
  if (typeof value !== "string") {
    throw new InvalidOwnerTicketInputError("project must be a string or null");
  }
  const trimmed = value.trim();
  if (!trimmed) return null;
  if (trimmed.length > MAX_FIELD_LENGTH || CONTROL_CHAR_PATTERN.test(trimmed)) {
    throw new InvalidOwnerTicketInputError("project is invalid");
  }
  return trimmed;
}

export function normalizeSessionId(value: unknown): string | null {
  if (typeof value !== "string") return null;
  const trimmed = value.trim();
  if (!trimmed || trimmed.length > MAX_FIELD_LENGTH || CONTROL_CHAR_PATTERN.test(trimmed)) {
    return null;
  }
  return trimmed;
}

/** 券の発行入力を検証・正規化する。入口と証拠の組が合わない場合も拒否する。 */
export function normalizeIssueOwnerTicketInput(input: IssueOwnerTicketInput): NormalizedIssueOwnerTicketInput {
  if (!isOwnerTicketIssuedVia(input.issuedVia)) {
    throw new InvalidOwnerTicketInputError(`unsupported issuedVia: ${String(input.issuedVia)}`);
  }
  if (!isOwnerTicketEvidence(input.evidence)) {
    throw new InvalidOwnerTicketInputError(`unsupported evidence: ${String(input.evidence)}`);
  }
  if (!evidenceAllowedForIssuedVia(input.issuedVia, input.evidence)) {
    throw new InvalidOwnerTicketInputError(
      `evidence ${input.evidence} is not allowed for issuedVia ${input.issuedVia}`,
    );
  }
  const issuedBy = normalizeRequiredField("issuedBy", input.issuedBy);
  const proposalId = normalizeRequiredField("proposalId", input.proposalId);
  const requestId = normalizeRequiredField("requestId", input.requestId);
  const project = normalizeOptionalProject(input.project);
  let nowMs: number | undefined;
  if (input.nowMs !== undefined) {
    if (typeof input.nowMs !== "number" || !Number.isFinite(input.nowMs) || input.nowMs <= 0) {
      throw new InvalidOwnerTicketInputError("nowMs must be a positive finite number");
    }
    nowMs = Math.floor(input.nowMs);
  }
  return {
    issuedVia: input.issuedVia,
    evidence: input.evidence,
    issuedBy,
    proposalId,
    requestId,
    project,
    ...(nowMs !== undefined ? { nowMs } : {}),
  };
}
