/**
 * 組織キー予算の画面の小さな部品 (上限の入力欄・使用の割合・問題の一覧・ページ送り)。
 * 既存の WebUI と同じ `foundation-form` と色のトークンを使う。
 */
import type { ReactNode } from "react";
import type { OkbLimit, OkbPeriodUsage } from "../../lib/org-budget-api.js";
import { describeError, fmtLimit, fmtUsd, percentOf, usageRatio, usedOf } from "../../lib/org-budget-format.js";
import type { LimitText } from "./limit-form.js";

export function LimitFields({ label, value, onChange, hint }: {
  label: string;
  value: LimitText;
  onChange: (next: LimitText) => void;
  hint?: string;
}) {
  return (
    <fieldset className="space-y-1">
      <legend className="text-[11px] text-subtle">{label}{hint ? ` (${hint})` : ""}</legend>
      <div className="flex items-center gap-1">
        <input className="foundation-form text-sm w-28" inputMode="decimal" aria-label={`${label} USD`} placeholder="上限なし"
          value={value.usd} onChange={(e) => onChange({ ...value, usd: e.target.value })} />
        <span className="text-xs text-subtle">USD</span>
        <input className="foundation-form text-sm w-24" inputMode="numeric" aria-label={`${label} 回数`} placeholder="上限なし"
          value={value.turns} onChange={(e) => onChange({ ...value, turns: e.target.value })} />
        <span className="text-xs text-subtle">回</span>
      </div>
    </fieldset>
  );
}

export function CountField({ label, value, onChange }: { label: string; value: string; onChange: (next: string) => void }) {
  return (
    <label className="space-y-1">
      <span className="text-[11px] text-subtle block">{label}</span>
      <input className="foundation-form text-sm w-28" inputMode="numeric" aria-label={label} placeholder="上限なし"
        value={value} onChange={(e) => onChange(e.target.value)} />
    </label>
  );
}

export function ReasonField({ value, onChange, label = "理由 (管理の記録に残ります)" }: { value: string; onChange: (next: string) => void; label?: string }) {
  return (
    <label className="space-y-1 flex-1 min-w-[200px]">
      <span className="text-[11px] text-subtle block">{label}</span>
      <input className="foundation-form text-sm w-full" aria-label={label} maxLength={500} value={value} onChange={(e) => onChange(e.target.value)} />
    </label>
  );
}

const toneOf = (percent: number | null): string => (percent === null ? "bg-muted" : percent >= 100 ? "bg-danger" : percent >= 80 ? "bg-warn" : "bg-ok");
const textToneOf = (percent: number | null): string => (percent === null ? "text-subtle" : percent >= 100 ? "text-danger" : percent >= 80 ? "text-warn" : "text-text");

/** 期間 1 つの使用の割合 (D7)。 `showAmount` で金額も添える (持ち主だけが見る画面なので既定で添える)。 */
export function UsageMeter({ label, usage, limit, showAmount = true }: {
  label: string;
  usage: OkbPeriodUsage;
  limit: OkbLimit | null | undefined;
  showAmount?: boolean;
}) {
  const used = usedOf(usage);
  const percent = percentOf(usageRatio(used, limit));
  const reserved = usage.reserved.usd > 0 || usage.reserved.turns > 0;
  return (
    <div className="min-w-[160px] space-y-0.5" title={`上限: ${fmtLimit(limit)}`}>
      <div className="flex items-baseline justify-between gap-2 text-[11px]">
        <span className="text-subtle">{label}</span>
        <span className={`font-semibold ${textToneOf(percent)}`} data-testid={`usage-${label}`}>{percent === null ? "上限なし" : `${percent}%`}</span>
      </div>
      <div className="h-1.5 rounded bg-muted overflow-hidden" role="meter" aria-label={`${label}の使用の割合`}
        aria-valuemin={0} aria-valuemax={100} aria-valuenow={percent === null ? undefined : Math.min(100, percent)}>
        <div className={`h-full ${toneOf(percent)}`} style={{ width: `${percent === null ? 0 : Math.min(100, percent)}%` }} />
      </div>
      {showAmount && (
        <div className="text-[11px] text-subtle">
          {fmtUsd(used.usd)}・{used.turns.toLocaleString("en-US")} 回{reserved ? ` (うち予約中 ${fmtUsd(usage.reserved.usd)})` : ""}
        </div>
      )}
    </div>
  );
}

export function ErrorBox({ error, companyName }: { error: unknown; companyName?: (id: string) => string }) {
  if (!error) return null;
  const { title, items } = describeError(error, companyName);
  return (
    <div role="alert" className="rounded border border-danger/50 bg-danger/10 px-3 py-2 text-xs text-danger space-y-1">
      <div className="font-semibold">{title}</div>
      {items.length > 0 && (
        <ul className="list-disc pl-5 space-y-0.5">
          {items.map((item, index) => <li key={index}>{item}</li>)}
        </ul>
      )}
    </div>
  );
}

export function Notice({ text }: { text: string | null }) {
  return text ? <span className="text-xs text-ok" role="status">{text}</span> : null;
}

export function Pager({ total, offset, pageSize, onChange, unit = "件" }: {
  total: number;
  offset: number;
  pageSize: number;
  onChange: (offset: number) => void;
  unit?: string;
}) {
  return (
    <div className="flex items-center gap-2 text-xs text-subtle">
      <span>{total === 0 ? `0 ${unit}` : `${offset + 1}–${Math.min(offset + pageSize, total)} / ${total} ${unit}`}</span>
      <button type="button" className="px-2 py-1 rounded border border-border disabled:opacity-50" disabled={offset === 0}
        onClick={() => onChange(Math.max(0, offset - pageSize))}>前へ</button>
      <button type="button" className="px-2 py-1 rounded border border-border disabled:opacity-50" disabled={offset + pageSize >= total}
        onClick={() => onChange(offset + pageSize)}>次へ</button>
    </div>
  );
}

export function Panel({ title, description, children, actions }: { title: string; description?: ReactNode; children: ReactNode; actions?: ReactNode }) {
  return (
    <section className="border border-border rounded p-3 bg-surface space-y-3 text-sm">
      <header className="flex flex-wrap items-start gap-2">
        <div className="flex-1 min-w-[200px]">
          <h2 className="font-semibold">{title}</h2>
          {description && <p className="text-xs text-subtle mt-0.5">{description}</p>}
        </div>
        {actions}
      </header>
      {children}
    </section>
  );
}

export const primaryButton = "px-3 py-1 rounded bg-accent text-white text-xs disabled:opacity-50";
export const secondaryButton = "px-3 py-1 rounded border border-border text-xs disabled:opacity-50";
export const dangerButton = "px-3 py-1 rounded border border-danger text-danger text-xs disabled:opacity-50";
