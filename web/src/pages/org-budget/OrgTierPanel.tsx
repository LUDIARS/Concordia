/**
 * 組織の段 (ベンダーごと) の上限と取り置き (spec/feature/org-key-budget.md §5.1・§7.1)。
 * 月の USD は必須 (CC-OKB-INV-03)。 取り置きは本社と Cc 自身の分で、 子会社の月の合計 + 取り置き ≦ 組織の月 (CC-OKB-INV-04)。
 * 保存で 400 が返ったら問題の一覧を出す。
 */
import { useEffect, useState } from "react";
import { OKB_VENDORS, type OkbOrg, type OkbVendor, type OrgBudgetClient } from "../../lib/org-budget-api.js";
import { parseLimitValue, VENDOR_LABEL } from "../../lib/org-budget-format.js";
import { limitToText, textToLimit, type LimitText } from "./limit-form.js";
import { ErrorBox, LimitFields, Notice, Panel, primaryButton, ReasonField, UsageMeter } from "./parts.js";

export function OrgTierPanel({ client, companyName, onSaved }: {
  client: OrgBudgetClient;
  companyName: (id: string) => string;
  onSaved: () => void;
}) {
  const [orgs, setOrgs] = useState<OkbOrg[] | null>(null);
  const [error, setError] = useState<unknown>(null);

  const load = async () => {
    try {
      setOrgs((await client.orgs()).orgs);
      setError(null);
    } catch (e) {
      setError(e);
    }
  };
  useEffect(() => { void load(); }, [client]);

  return (
    <Panel
      title="組織の段"
      description="組織キーの使用の総額をベンダーごとに抑えます。月の USD を入れるまで、そのベンダーの組織キーでは呼びません。"
    >
      <ErrorBox error={error} />
      {orgs && OKB_VENDORS.map((vendor) => {
        const org = orgs.find((entry) => entry.vendor === vendor) ?? null;
        return <OrgVendorForm key={vendor} vendor={vendor} org={org} client={client} companyName={companyName} onSaved={() => { void load(); onSaved(); }} />;
      })}
    </Panel>
  );
}

function OrgVendorForm({ vendor, org, client, companyName, onSaved }: {
  vendor: OkbVendor;
  org: OkbOrg | null;
  client: OrgBudgetClient;
  companyName: (id: string) => string;
  onSaved: () => void;
}) {
  const [day, setDay] = useState<LimitText>(limitToText(org?.config?.day));
  const [month, setMonth] = useState<LimitText>(limitToText(org?.config?.month));
  const [reserve, setReserve] = useState(org?.config ? String(org.config.reserve_usd) : "0");
  const [reason, setReason] = useState("");
  const [error, setError] = useState<unknown>(null);
  const [notice, setNotice] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);

  const save = async () => {
    const bad: string[] = [];
    const body = { day: textToLimit(day, "日", bad), month: textToLimit(month, "月", bad), reserve_usd: 0, reason: reason.trim() };
    const reserveUsd = parseLimitValue(reserve, false);
    if (reserveUsd === undefined || reserveUsd === null) bad.push("取り置き (0 以上の USD)");
    else body.reserve_usd = reserveUsd;
    if (bad.length > 0) {
      setError(new Error(`読めない値があります: ${bad.join("、")}`));
      return;
    }
    setBusy(true);
    try {
      await client.putOrg(vendor, body);
      setError(null);
      setNotice("保存しました");
      setReason("");
      onSaved();
    } catch (e) {
      setError(e);
      setNotice(null);
    } finally {
      setBusy(false);
    }
  };

  return (
    <div className="border-t border-border pt-3 space-y-2" data-testid={`org-${vendor}`}>
      <div className="flex flex-wrap items-center gap-2">
        <h3 className="font-medium">{VENDOR_LABEL[vendor]}</h3>
        {!org?.config && <span className="text-[11px] rounded px-1.5 py-0.5 bg-danger/10 text-danger">未設定 (呼びません)</span>}
        {org?.config && !org.reserve_ok && <span className="text-[11px] rounded px-1.5 py-0.5 bg-warn/20 text-warn">取り置きが足りません</span>}
      </div>
      {org && (
        <div className="flex flex-wrap gap-4">
          <UsageMeter label="今日" usage={org.usage.day} limit={org.config?.day} />
          <UsageMeter label="今月" usage={org.usage.month} limit={org.config?.month} />
        </div>
      )}
      <div className="flex flex-wrap items-end gap-3">
        <LimitFields label={`${VENDOR_LABEL[vendor]} の日`} value={day} onChange={setDay} />
        <LimitFields label={`${VENDOR_LABEL[vendor]} の月`} hint="USD は必須" value={month} onChange={setMonth} />
        <label className="space-y-1">
          <span className="text-[11px] text-subtle block">取り置き (本社と Cc 自身の分)</span>
          <span className="flex items-center gap-1">
            <input className="foundation-form text-sm w-28" inputMode="decimal" aria-label={`${VENDOR_LABEL[vendor]} の取り置き USD`}
              value={reserve} onChange={(e) => setReserve(e.target.value)} />
            <span className="text-xs text-subtle">USD</span>
          </span>
        </label>
      </div>
      <div className="flex flex-wrap items-end gap-2">
        <ReasonField value={reason} onChange={setReason} />
        <button type="button" className={primaryButton} disabled={busy} onClick={() => void save()}>保存</button>
        <Notice text={notice} />
      </div>
      <ErrorBox error={error} companyName={companyName} />
    </div>
  );
}
