/**
 * 進捗と状態の JSON (spec/feature/discord-progress-status-silence.md)。
 * 正本は既存の desktop_plan と作業段階で、ここは読み取りの投影。session_task_records は複製しない。
 *
 * @implements CC-PROGRESS-STATUS-01
 */

import { WORK_PHASE_LABELS, type WorkPhaseView } from "../work/session-work-phase.js";
import { SESSION_PLAN_METADATA_KEY, readSessionPlanValue, type SessionPlanState } from "./plan-state.js";
import { sessionPlanStatus } from "./plan-posts.js";
import { PROGRESS_STATUS_DROP_REASON } from "./progress-status-policy.js";

export const PROGRESS_STATUS_KIND = PROGRESS_STATUS_DROP_REASON;

export interface ProgressStatusDocument {
  kind: typeof PROGRESS_STATUS_KIND;
  plan: {
    phase: SessionPlanState["phase"];
    status: string | null;
    steps: SessionPlanState["steps"];
    summary: SessionPlanState["summary"];
    updated_at: number;
  } | null;
  work_phase: {
    phase: WorkPhaseView["phase"];
    label: string;
    revision: number;
    design_summary: string;
    reason: string;
    approval_reference: string | null;
    updated_at: number | null;
  };
}

function planFromMetadata(metadata: unknown): SessionPlanState | null {
  if (!metadata || typeof metadata !== "object" || Array.isArray(metadata)) return null;
  return readSessionPlanValue((metadata as Record<string, unknown>)[SESSION_PLAN_METADATA_KEY]);
}

/** 保存済みのプランと作業段階を、質問の payload と同じく 1 つの JSON にする。 */
export function buildProgressStatusDocument(metadata: unknown, workPhase: WorkPhaseView): ProgressStatusDocument {
  const plan = planFromMetadata(metadata);
  return {
    kind: PROGRESS_STATUS_KIND,
    plan: plan ? {
      phase: plan.phase,
      status: sessionPlanStatus(plan),
      steps: plan.steps,
      summary: plan.summary,
      updated_at: plan.updated_at,
    } : null,
    work_phase: {
      phase: workPhase.phase,
      label: WORK_PHASE_LABELS[workPhase.phase],
      revision: workPhase.revision,
      design_summary: workPhase.design_summary,
      reason: workPhase.reason,
      approval_reference: workPhase.approval_reference,
      updated_at: workPhase.updated_at,
    },
  };
}
