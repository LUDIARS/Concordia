/**
 * 届いたプラン更新 (デスクトップの Claude アプリの hook・agy の CLI) を、 セッションへ反映する
 * (spec/feature/session-plan-discord.md)。
 *
 * - プラン全体を組み立て直して metadata に保存する (状態の 1 行 `status` も一緒に持つ)。
 * - ステップを session_task_records へ写す (Discord の状態カードと残作業の判定が読む)。
 * - 状態が変わったとき・サマリが出たときの本文は組み立てる。 Discord へは出さない
 *   (spec/feature/discord-progress-status-silence.md)。 変わった更新は progress_status
 *   イベントの JSON を足し、WebUI の session-logs がそれを読む。
 *
 * @implements SPEC-SESSION-PLAN-DISCORD
 */

import type { ChatRepo } from "../../db/chat-repo.js";
import type { SessionTaskRecordsRepo } from "../../db/session-task-records-repo.js";
import type { SessionsRepo } from "../../db/sessions-repo.js";
import type { SessionRow } from "../../shared/types.js";
import {
  applySessionPlanCall,
  SESSION_PLAN_METADATA_KEY,
  parseSessionPlanCall,
  readSessionPlan,
} from "../../session-plan/plan-state.js";
import { appendProgressStatusEvent } from "../../session-plan/progress-status-event.js";
import { deliverProgressStatusToDiscord, PROGRESS_STATUS_DROP_REASON } from "../../session-plan/progress-status-policy.js";
import { sessionPlanAuthorLabel, sessionPlanPost, sessionPlanStatus } from "../../session-plan/plan-posts.js";
import { readSessionWorkPhase } from "../../work/session-work-phase.js";

export interface SessionPlanEventDeps {
  repo: Pick<SessionsRepo, "mergeMetadata" | "appendEvent">;
  sessionTaskRecords: Pick<SessionTaskRecordsRepo, "applyTaskUpdate">;
  chat: Pick<ChatRepo, "insert">;
  /** 保存した system 投稿を配る (session_id 付きの system 投稿は egress がセッションのスレッドへ送る)。 */
  announce(message: Awaited<ReturnType<ChatRepo["insert"]>>): void;
}

export interface SessionPlanEventResult {
  status: string | null;
  posted: boolean;
  /** 本文は保存済みで、Discord へは出さなかった理由。変化が無ければ null。 */
  drop_reason: typeof PROGRESS_STATUS_DROP_REASON | null;
}

/** プラン更新 1 件を反映する。 payload の形が違えば何もせず null。 */
export async function applySessionPlanEvent(
  deps: SessionPlanEventDeps,
  session: Pick<SessionRow, "id" | "metadata" | "provider"> & Partial<Pick<SessionRow, "repo_path" | "branch" | "current_task">>,
  payload: unknown,
  nowSec: number,
): Promise<SessionPlanEventResult | null> {
  const call = parseSessionPlanCall(payload);
  if (!call) return null;
  const previous = readSessionPlan(session.metadata);
  const next = applySessionPlanCall(previous, call, nowSec);
  const status = sessionPlanStatus(next);
  const metadata = metadataRecord(session.metadata);
  metadata[SESSION_PLAN_METADATA_KEY] = { ...next, status };
  await deps.repo.mergeMetadata(session.id, { [SESSION_PLAN_METADATA_KEY]: metadata[SESSION_PLAN_METADATA_KEY] });
  if (next.steps.length > 0) {
    await deps.sessionTaskRecords.applyTaskUpdate({
      session_id: session.id,
      todos: next.steps.map((step) => ({ content: step.content, activeForm: step.content, status: step.status })),
      nowSec,
    });
  }
  const text = sessionPlanPost(previous, next);
  if (text === null) return { status, posted: false, drop_reason: null };
  await appendProgressStatusEvent(deps.repo, {
    sessionId: session.id,
    now: nowSec,
    metadata,
    workPhase: readSessionWorkPhase({
      repo_path: session.repo_path ?? "",
      branch: session.branch ?? null,
      current_task: session.current_task ?? null,
      metadata: JSON.stringify(metadata),
    }),
  });
  if (!deliverProgressStatusToDiscord()) return { status, posted: false, drop_reason: PROGRESS_STATUS_DROP_REASON };
  deps.announce(await deps.chat.insert({
    channel: "system",
    session_id: session.id,
    author_label: sessionPlanAuthorLabel(session.provider),
    text,
    in_reply_to: null,
    is_actionable: false,
  }));
  return { status, posted: true, drop_reason: null };
}

function metadataRecord(raw: string | null): Record<string, unknown> {
  if (!raw) return {};
  try {
    const parsed = JSON.parse(raw) as unknown;
    if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) return { ...(parsed as Record<string, unknown>) };
  } catch {
    // 壊れた metadata からはプランの投影だけを残す。
  }
  return {};
}
