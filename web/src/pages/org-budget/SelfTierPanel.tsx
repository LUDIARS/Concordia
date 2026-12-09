/**
 * Cc 自身の枠 (ワンショット・分類・巡回)。 上限は任意で、 本社の会社の段にも入る (spec/feature/org-key-budget.md §5.1)。
 */
import { useEffect, useState } from "react";
import type { OkbSelf, OrgBudgetClient } from "../../lib/org-budget-api.js";
import { limitToText, textToLimit, type LimitText } from "./limit-form.js";
import { ErrorBox, LimitFields, Notice, Panel, primaryButton, ReasonField, UsageMeter } from "./parts.js";

export function SelfTierPanel({ client }: { client: OrgBudgetClient }) {
  const [self, setSelf] = useState<OkbSelf | null>(null);
  const [day, setDay] = useState<LimitText>(limitToText(null));
  const [month, setMonth] = useState<LimitText>(limitToText(null));
  const [reason, setReason] = useState("");
  const [error, setError] = useState<unknown>(null);
  const [notice, setNotice] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);

  const load = async (fill: boolean) => {
    try {
      const next = await client.self();
      setSelf(next);
      if (fill) {
        setDay(limitToText(next.config?.day));
        setMonth(limitToText(next.config?.month));
      }
    } catch (e) {
      setError(e);
    }
  };
  useEffect(() => { void load(true); }, [client]);

  const save = async () => {
    const bad: string[] = [];
    const body = { day: textToLimit(day, "日", bad), month: textToLimit(month, "月", bad), reason: reason.trim() };
    if (bad.length > 0) {
      setError(new Error(`読めない値があります: ${bad.join("、")}`));
      return;
    }
    setBusy(true);
    try {
      await client.putSelf(body);
      setError(null);
      setNotice("保存しました");
      setReason("");
      await load(false);
    } catch (e) {
      setError(e);
      setNotice(null);
    } finally {
      setBusy(false);
    }
  };

  return (
    <Panel title="Cc 自身の枠" description="人を持たない Cc 自身の推論 (ワンショット・分類・巡回) の上限です。空欄は上限なし (本社の段で抑えます)。">
      {self && (
        <div className="flex flex-wrap gap-4">
          <UsageMeter label="今日" usage={self.usage.day} limit={self.config?.day} />
          <UsageMeter label="今月" usage={self.usage.month} limit={self.config?.month} />
        </div>
      )}
      <div className="flex flex-wrap items-end gap-3">
        <LimitFields label="Cc 自身の日" value={day} onChange={setDay} />
        <LimitFields label="Cc 自身の月" value={month} onChange={setMonth} />
      </div>
      <div className="flex flex-wrap items-end gap-2">
        <ReasonField value={reason} onChange={setReason} />
        <button type="button" className={primaryButton} disabled={busy} onClick={() => void save()}>保存</button>
        <Notice text={notice} />
      </div>
      <ErrorBox error={error} />
    </Panel>
  );
}
