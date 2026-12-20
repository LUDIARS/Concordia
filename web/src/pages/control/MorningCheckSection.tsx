/**
 * Web `/control` の「朝の確認」セクション (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
 *
 * - `pending` の起動提案を種類ごと (`owner-task` / `kaizen-fix` / `agent-request`) の固定順に分けて並べる。
 * - 非 `pending` (起動済み・起動失敗・見送り・期限切れ) はこの欄には含めない。
 */
import type { ReactNode } from "react";
import type { LaunchProposalKind, LaunchProposalView } from "./controlApi.js";

export const MORNING_CHECK_KIND_ORDER: readonly LaunchProposalKind[] = [
  "owner-task",
  "kaizen-fix",
  "agent-request",
];

export const MORNING_CHECK_KIND_LABELS: Record<LaunchProposalKind, string> = {
  "owner-task": "本人のタスク",
  "kaizen-fix": "カイゼン",
  "agent-request": "出し手の依頼",
};

export interface MorningCheckGroup {
  readonly kind: LaunchProposalKind;
  readonly label: string;
  readonly proposals: readonly LaunchProposalView[];
}

/** `pending` の提案だけを 3 種類の固定順 (`owner-task` / `kaizen-fix` / `agent-request`) にグルーピングする。 */
export function groupPendingProposalsByKind(
  proposals: readonly LaunchProposalView[],
): MorningCheckGroup[] {
  const buckets = new Map<LaunchProposalKind, LaunchProposalView[]>();
  for (const kind of MORNING_CHECK_KIND_ORDER) {
    buckets.set(kind, []);
  }
  for (const proposal of proposals) {
    if (proposal.state !== "pending") continue;
    buckets.get(proposal.kind)?.push(proposal);
  }
  return MORNING_CHECK_KIND_ORDER.map((kind) => ({
    kind,
    label: MORNING_CHECK_KIND_LABELS[kind],
    proposals: buckets.get(kind)!,
  }));
}

export function MorningCheckSection({
  proposals,
  renderProposal,
}: {
  proposals: readonly LaunchProposalView[];
  renderProposal: (proposal: LaunchProposalView) => ReactNode;
}) {
  const groups = groupPendingProposalsByKind(proposals);
  const totalPending = groups.reduce((sum, group) => sum + group.proposals.length, 0);
  const nonEmptyGroups = groups.filter((group) => group.proposals.length > 0);

  return (
    <section className="space-y-4" aria-label="朝の確認" data-morning-check="true">
      <div className="flex flex-wrap items-baseline justify-between gap-2">
        <h3 className="text-base font-semibold">朝の確認 ({totalPending})</h3>
        <div className="flex flex-wrap gap-3 text-xs text-subtle">
          {groups.map((group) => (
            <span key={group.kind} data-kind-count={group.kind}>
              {group.label}: {group.proposals.length} 件
            </span>
          ))}
        </div>
      </div>

      {totalPending === 0 ? (
        <p className="text-subtle text-sm">朝の確認待ちの提案はありません。</p>
      ) : (
        <div className="space-y-4">
          {nonEmptyGroups.map((group) => (
            <section
              key={group.kind}
              className="space-y-2"
              aria-label={group.label}
              data-proposal-kind={group.kind}
            >
              <h4 className="text-sm font-medium text-subtle">
                {group.label} ({group.proposals.length})
              </h4>
              <div className="space-y-3">
                {group.proposals.map((proposal) => renderProposal(proposal))}
              </div>
            </section>
          ))}
        </div>
      )}
    </section>
  );
}
