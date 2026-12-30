import type { AutoLoopEffective } from "../../../api.js";

/**
 * 実効値 (いま巡回しているか) と止まっている理由。 下の切り替えは保存値で、 実効値が OFF の間は保存しても巡回しない
 * (spec/feature/org-key-budget.md §12 の D9)。
 */
export function AutoLoopEffectiveState({ effective, readOnly = false }: { effective: AutoLoopEffective | undefined; readOnly?: boolean }) {
  if (!effective) return <p role="status" className="text-sm">実効の状態を取得できませんでした。</p>;
  return <div className="space-y-1.5 rounded-md border border-border p-3" aria-label="オートループの実効の状態">
    <p className="text-sm font-medium">実効: <span data-testid="auto-loop-effective">{effective.running ? "ON (巡回中)" : "OFF"}</span></p>
    {!effective.running && <>
      <ul className="list-disc pl-5 text-sm">
        {effective.reasons.map(reason => <li key={reason.code}>{reason.text}</li>)}
      </ul>
      {!readOnly && <p className="text-xs text-muted-foreground">下の切り替えは保存した設定です。実効が OFF の間は、ON にしても巡回しません。</p>}
    </>}
  </div>;
}
