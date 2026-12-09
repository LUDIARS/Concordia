/**
 * 会社の同時セッション (組織キーで動いているセッションの数 / 上限) (spec/feature/org-key-budget.md §6.1 の 5・持ち主の判断 D8)。
 * 数えるのは組織キーのセッションだけで、 持ち主本人の個人契約のセッションは数えない。 上限に達した会社では、
 * 新しい組織キーのセッション (相談) を始めない。
 */
import type { OkbCompanySessions } from "../../lib/org-budget-api.js";

export function CompanySessions({ sessions }: { sessions: OkbCompanySessions | undefined }) {
  if (!sessions) return null;
  return (
    <div className="text-[11px] text-subtle" data-testid="company-sessions">
      <div>同時セッション (組織キー)</div>
      <div className="text-sm text-text tabular-nums">
        {sessions.active}
        <span className="text-subtle text-xs"> / {sessions.max === null ? "上限なし" : sessions.max}</span>
        {sessions.reached && <span className="ml-1 rounded px-1 py-0.5 bg-danger/10 text-danger" role="status">上限</span>}
      </div>
      {sessions.max_per_person !== null && <div>人ごと {sessions.max_per_person}</div>}
    </div>
  );
}
