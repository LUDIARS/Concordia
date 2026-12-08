/**
 * セッション画面の進捗と状態 (spec/feature/discord-progress-status-silence.md)。
 * session-logs が progress_status イベントの JSON を読んで渡す。管制が OFF でもこの画面に残る。
 */
import type { ProgressStatusDocument } from "../../api.js";

const STEP_MARK: Record<string, string> = { completed: "✅", in_progress: "▶", pending: "⏳" };

export function ProgressStatusPanel({ value }: { value: ProgressStatusDocument | null | undefined }) {
  if (!value) return null;
  const steps = value.plan?.steps ?? [];
  return (
    <section aria-label="進捗と状態" className="rounded border border-border bg-surface p-3 text-sm">
      <h2 className="font-semibold">進捗と状態</h2>
      <p>作業段階: {value.work_phase.label}</p>
      {value.work_phase.design_summary && <p className="whitespace-pre-wrap break-words text-subtle">{value.work_phase.design_summary}</p>}
      <p>プラン: {value.plan?.status ?? "まだありません"}</p>
      {steps.length > 0 && <ol className="mt-1 space-y-0.5">{steps.map((step, index) => (
        <li key={`${index}-${step.content}`} data-status={step.status}>{STEP_MARK[step.status] ?? "・"} {step.content}</li>
      ))}</ol>}
      {value.plan?.summary?.recap && <p className="mt-1 whitespace-pre-wrap break-words">{value.plan.summary.recap}</p>}
    </section>
  );
}
