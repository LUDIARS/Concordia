/**
 * 組織キー予算の管理の画面 (F18 B7)。 持ち主だけが使う画面で、 読み出しを含めて管理トークンを求める。
 *
 * タブ: 上限 (停止スイッチ・組織の段・会社の段・Cc 自身) / 人 / 記録 / HMAC の鍵。
 * 金額は WebUI だけで見せる (J4)。 本人の残りは、 当面は持ち主がここで見て割合で伝える (D7)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.1・§7.2・§7.3・§10.2・§11 (B7)
 */
import { useCallback, useEffect, useState } from "react";
import { orgBudgetApi, type OkbCompany, type OrgBudgetClient } from "../lib/org-budget-api.js";
import { CompanyPanel } from "./org-budget/CompanyPanel.js";
import { HmacKeysPanel } from "./org-budget/HmacKeysPanel.js";
import { OrgTierPanel } from "./org-budget/OrgTierPanel.js";
import { PeoplePanel } from "./org-budget/PeoplePanel.js";
import { RecordsPanel } from "./org-budget/RecordsPanel.js";
import { SelfTierPanel } from "./org-budget/SelfTierPanel.js";
import { StopSwitchPanel } from "./org-budget/StopSwitchPanel.js";

type Tab = "limits" | "people" | "records" | "keys";
const TABS: { tab: Tab; label: string }[] = [
  { tab: "limits", label: "上限" },
  { tab: "people", label: "人" },
  { tab: "records", label: "記録" },
  { tab: "keys", label: "HMAC の鍵" },
];

export function OrgBudget({ client = orgBudgetApi }: { client?: OrgBudgetClient }) {
  const [tab, setTab] = useState<Tab>("limits");
  const [companies, setCompanies] = useState<OkbCompany[] | null>(null);
  const [companiesError, setCompaniesError] = useState<unknown>(null);

  const loadCompanies = useCallback(async () => {
    try {
      setCompanies((await client.companies()).companies);
      setCompaniesError(null);
    } catch (e) {
      setCompaniesError(e);
    }
  }, [client]);
  useEffect(() => { void loadCompanies(); }, [loadCompanies]);

  const companyName = (id: string): string => companies?.find((company) => company.company_id === id)?.name ?? id;
  const missingCount = (companies ?? []).filter((company) => company.required_missing).length;

  return (
    <div className="space-y-4 max-w-6xl">
      <header className="space-y-1">
        <h1 className="text-lg font-semibold">組織キー予算</h1>
        <p className="text-subtle text-sm">
          組織名義の API キーで動かす起動 (相談 API と Cc 自身のワンショット) の使用上限です。組織・会社・人 (または Cc 自身)
          の 3 段で、どれか 1 つでも足りなければ止めます。日と月は日本時間で区切ります。個人の契約の使用は数えません。
        </p>
      </header>

      <div role="tablist" className="flex flex-wrap gap-1 text-sm">
        {TABS.map((entry) => (
          <button key={entry.tab} type="button" role="tab" aria-selected={tab === entry.tab}
            className={`px-3 py-1 rounded ${tab === entry.tab ? "bg-accent text-white" : "border border-border"}`}
            onClick={() => setTab(entry.tab)}>
            {entry.label}
            {entry.tab === "limits" && missingCount > 0 && <span className="ml-1 rounded-full bg-danger px-1.5 text-[11px] text-white">{missingCount}</span>}
          </button>
        ))}
      </div>

      {tab === "limits" && (
        <div className="space-y-4">
          <StopSwitchPanel client={client} />
          <OrgTierPanel client={client} companyName={companyName} onSaved={() => void loadCompanies()} />
          <CompanyPanel client={client} companies={companies} error={companiesError} companyName={companyName} onSaved={() => void loadCompanies()} />
          <SelfTierPanel client={client} />
        </div>
      )}
      {tab === "people" && <PeoplePanel client={client} companies={companies ?? []} companyName={companyName} />}
      {tab === "records" && <RecordsPanel client={client} />}
      {tab === "keys" && <HmacKeysPanel client={client} />}
    </div>
  );
}
