/**
 * 指令ブリッジ経由の出し手依頼の受け口 (`POST /v1/instructions/desk-requests`)。
 *
 * - 依頼窓口 (`desk_requests` / `DeskService.submit`) の起動経路を一切通さない。
 * - 5 つの出し手 (`dots` / `duet` / `muse` / `grok` / `gemini`) を同列に扱い、`LaunchProposalsService.createOrFind` で
 *   `kind: "agent-request"`・`state: "pending"` の提案だけを作成する (CC-UL-INV-06 / 07 / 18)。
 * - 本文に券・承認・持ち主の指示を名乗る語句が書かれていても扱いを一切変えず、起動しない。
 * - 同じ `request_id` の再送は最初の提案を返し、提案を増やさない。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { createHash } from "node:crypto";
import { z } from "zod";
import { isInstructionAgent, type InstructionAgent } from "../agent-instructions/instruction-policy.js";
import {
  InvalidLaunchProposalInputError,
  LAUNCH_PROPOSAL_UNAVAILABLE_ERROR,
  LaunchProposalUnavailableError,
} from "../launch-proposals/proposal-domain.js";
import type { LaunchProposalsService } from "../launch-proposals/service.js";
import type { Awaitable } from "../shared/awaitable.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:7becb51a */
import augurContract_df89378e from './desk-agent-intake.contract.js'; /* augur-inject:contract-predicate:3d60cf59 */

const CONTROL_CHAR_PATTERN = /[\u0000-\u001F\u007F]/;
const MAX_BODY_LENGTH = 32_000;
const DERIVED_TITLE_MAX_CHARS = 120;

const RequestSchema = z.object({
  request_id: z.string().trim().min(1).max(100).refine((v) => !CONTROL_CHAR_PATTERN.test(v)),
  project: z.string().trim().min(1).max(100).refine((v) => !CONTROL_CHAR_PATTERN.test(v)).optional(),
  title: z.string().trim().min(1).max(400).optional(),
  body: z.string().trim().min(1).max(MAX_BODY_LENGTH),
  agent: z.string().trim().min(1).max(64).optional(),
  issuer: z.string().trim().min(1).max(64).optional(),
  provider: z.enum(["claude", "codex"]).optional(),
  session_id: z.string().trim().min(1).max(200).refine((v) => !CONTROL_CHAR_PATTERN.test(v)).optional(),
}).strict();

export interface NormalizedAgentProposalIntake {
  readonly kind: "agent-request";
  readonly requestId: string;
  readonly sourceKey: string;
  readonly project: string | null;
  readonly title: string;
  readonly body: string;
  readonly issuer: InstructionAgent;
  readonly sessionId: string | null;
}

export type ParsedAgentProposalIntake =
  | { readonly ok: true; readonly value: NormalizedAgentProposalIntake }
  | { readonly ok: false; readonly error: string };

function deriveTitleFromBody(body: string): string {
  const firstLine = body
    .split(/\r?\n/u)
    .map((line) => line.replace(/\s+/gu, " ").trim())
    .find((line) => line.length > 0);
  if (!firstLine) return "出し手の依頼";
  const chars = Array.from(firstLine);
  return chars.length > DERIVED_TITLE_MAX_CHARS
    ? `${chars.slice(0, DERIVED_TITLE_MAX_CHARS - 1).join("")}…`
    : firstLine;
}

/**
 * 純関数: `POST /v1/instructions/desk-requests` の入力を検証し、
 * `request_id` 由来の同一性キー (`sourceKey`) と `kind: "agent-request"` の提案入力を組み立てる。
 * 未知の出し手名や不正な項目を拒否し、本文の名乗りで起動・承認へ昇格させない。
 */
export function parseAgentProposalIntake(body: unknown): ParsedAgentProposalIntake {
  const parsed = RequestSchema.safeParse(body);
  if (!parsed.success) {
    return { ok: false, error: "invalid_desk_request" };
  }
  const { request_id, project, title, body: text, agent, issuer, session_id } = parsed.data;
  if (agent !== undefined && !isInstructionAgent(agent)) {
    return { ok: false, error: "unknown_issuer" };
  }
  if (issuer !== undefined && !isInstructionAgent(issuer)) {
    return { ok: false, error: "unknown_issuer" };
  }
  if (agent !== undefined && issuer !== undefined && agent !== issuer) {
    return { ok: false, error: "conflicting_issuer" };
  }
  const resolvedIssuer: InstructionAgent = issuer ?? agent ?? "dots";
  const sourceKey = `agent-request:${createHash("sha256").update(request_id).digest("hex")}`;

  return {
    ok: true,
    value: {
      kind: "agent-request",
      requestId: request_id,
      sourceKey,
      project: project ?? null,
      title: title ?? deriveTitleFromBody(text),
      body: text,
      issuer: resolvedIssuer,
      sessionId: session_id ?? null,
    },
  };
}
// @ts-expect-error augur-inject
parseAgentProposalIntake = contract(parseAgentProposalIntake, { ...augurContract_df89378e, contractId: 'kaizen-agent-proposals-C-2303', mode: 'observe', sample: 1, where: 'src/api/desk-agent-intake.ts:71', rule: 'contract-wrap', id: 'df89378e' }); /* augur-inject:contract-wrap:df89378e */

export interface DeskAgentIntakeDeps {
  readonly launchProposals: Pick<LaunchProposalsService, "createOrFind">;
  /** 提案を新規登録したあとに管制カード (`agent-proposal`) を同期する任意フック。 */
  readonly syncCards?: () => Awaitable<unknown>;
  /** loopback から `session_id` 付きで送られたときに有効な管制セッションか確認する任意関数。 */
  readonly isControlSession?: (id: string) => Awaitable<boolean>;
}

export function createDeskAgentIntake(deps: DeskAgentIntakeDeps) {
  return async (body: unknown, publicRequest: boolean) => {
    const parsed = parseAgentProposalIntake(body);
    if (!parsed.ok) {
      return { status: 400 as const, body: { error: parsed.error } };
    }
    const intake = parsed.value;
    if (intake.sessionId && (publicRequest || !deps.isControlSession || !(await deps.isControlSession(intake.sessionId)))) {
      return { status: 403 as const, body: { error: "control_session_required" } };
    }

    try {
      const outcome = await deps.launchProposals.createOrFind({
        kind: intake.kind,
        sourceKey: intake.sourceKey,
        project: intake.project,
        title: intake.title,
        body: intake.body,
        originRef: intake.sessionId ?? intake.requestId,
        issuer: intake.issuer,
      });

      if (outcome.created && deps.syncCards) {
        try {
          await deps.syncCards();
        } catch {
          // 提案自体は永続化済み。カード同期失敗で受付を取り消さない (CC-NODE-07)。
        }
      }

      return {
        status: outcome.created ? (202 as const) : (200 as const),
        body: {
          proposal_id: outcome.proposal.id,
          request_id: outcome.proposal.id,
          kind: outcome.proposal.kind,
          state: outcome.proposal.state,
          issuer: outcome.proposal.issuer,
          duplicate: !outcome.created,
          launched: false,
          status: "pending_owner_approval",
          message: "受け付けました。持ち主の確認待ちです。",
          proposal: {
            id: outcome.proposal.id,
            kind: outcome.proposal.kind,
            state: outcome.proposal.state,
            project: outcome.proposal.project,
            title: outcome.proposal.title,
            issuer: outcome.proposal.issuer,
            source_key: outcome.proposal.source_key,
          },
        },
      };
    } catch (err) {
      if (err instanceof InvalidLaunchProposalInputError) {
        return { status: 400 as const, body: { error: err.code, message: err.message } };
      }
      if (err instanceof LaunchProposalUnavailableError) {
        return { status: 503 as const, body: { error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR } };
      }
      return { status: 503 as const, body: { error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR } };
    }
  };
}
