/**
 * 会社の段 (本社・各子会社) の上限と、 人の既定・同時セッション・新しい依頼者の数 (spec/feature/org-key-budget.md §5.4・§7.1)。
 * 子会社の月の USD は必須で、 欠けている会社 (`required_missing`) は組織キーでは呼ばないことを目立たせる。
 */
import { useState } from "react";
import type { OkbCompany, OkbCompanyConfig, OkbDefaults, OrgBudgetClient } from "../../lib/org-budget-api.js";
import { fmtLimit } from "../../lib/org-budget-format.js";
import { countToText, isEmptyLimit, limitToText, textToCount, textToLimit, type LimitText } from "./limit-form.js";
import { CompanySessions } from "./CompanySessions.js";
import { CountField, ErrorBox, LimitFields, Notice, Panel, primaryButton, ReasonField, secondaryButton, UsageMeter } from "./parts.js";

export function CompanyPanel({ client, companies, error, companyName, onSaved }: {
  client: OrgBudgetClient;
  companies: OkbCompany[] | null;
  error: unknown;
  companyName: (id: string) => string;
  onSaved: () => void;
}) {
  const missing = (companies ?? []).filter((company) => company.required_missing);
  return (
    <Panel
      title="会社の段"
      description="会社ごとの総額と、その会社の人の既定。子会社は月の USD を入れるまで組織キーでは呼びません。"
    >
      <ErrorBox error={error} />
      {missing.length > 0 && (
        <div role="alert" className="rounded border border-danger/50 bg-danger/10 px-3 py-2 text-xs text-danger" data-testid="required-missing">
          上限が欠けている会社 ({missing.length}): {missing.map((company) => company.name).join("、")}。月の USD を入れるまで、組織キーでは呼びません。
        </div>
      )}
      {companies?.length === 0 && <div className="text-xs text-subtle">会社はまだありません。</div>}
      {companies?.map((company) => (
        <CompanyRow key={company.company_id} company={company} client={client} companyName={companyName} onSaved={onSaved} />
      ))}
    </Panel>
  );
}

function CompanyRow({ company, client, companyName, onSaved }: {
  company: OkbCompany;
  client: OrgBudgetClient;
  companyName: (id: string) => string;
  onSaved: () => void;
}) {
  const [open, setOpen] = useState(company.required_missing);
  return (
    <div className="border-t border-border pt-3 space-y-2" data-testid={`company-${company.company_id}`}>
      <div className="flex flex-wrap items-center gap-2">
        <h3 className="font-medium">{company.name}</h3>
        <span className="text-[11px] text-subtle">{company.head_office ? "本社" : "子会社"}</span>
        {company.required_missing && <span className="text-[11px] rounded px-1.5 py-0.5 bg-danger/10 text-danger">上限が欠けています</span>}
        <button type="button" className={`${secondaryButton} ml-auto`} onClick={() => setOpen(!open)}>{open ? "閉じる" : "編集"}</button>
      </div>
      <div className="flex flex-wrap gap-4">
        <UsageMeter label="今日" usage={company.usage.day} limit={company.config?.day} />
        <UsageMeter label="今月" usage={company.usage.month} limit={company.config?.month} />
        <CompanySessions sessions={company.sessions} />
        {company.config && (
          <dl className="text-[11px] text-subtle grid grid-cols-[auto_1fr] gap-x-2">
            <dt>確認済みの人</dt><dd>日 {fmtLimit(company.config.verified_person?.day)} / 月 {fmtLimit(company.config.verified_person?.month)}</dd>
            <dt>新しい依頼者</dt><dd>日 {fmtLimit(company.config.newcomer_person?.day)} / 月 {fmtLimit(company.config.newcomer_person?.month)}</dd>
          </dl>
        )}
      </div>
      {open && <CompanyForm company={company} client={client} companyName={companyName} onSaved={onSaved} />}
    </div>
  );
}

interface DefaultsText { day: LimitText; month: LimitText }
const defaultsToText = (value: OkbDefaults | null | undefined): DefaultsText => ({ day: limitToText(value?.day), month: limitToText(value?.month) });

/** 両方が空なら null (会社の既定を使わず、 全体の初期値に任せる)。 */
function textToDefaults(text: DefaultsText, label: string, bad: string[]): OkbDefaults | null {
  if (isEmptyLimit(text.day) && isEmptyLimit(text.month)) return null;
  return { day: textToLimit(text.day, `${label}の日`, bad), month: textToLimit(text.month, `${label}の月`, bad) };
}

function CompanyForm({ company, client, companyName, onSaved }: {
  company: OkbCompany;
  client: OrgBudgetClient;
  companyName: (id: string) => string;
  onSaved: () => void;
}) {
  const config = company.config;
  const [day, setDay] = useState(limitToText(config?.day));
  const [month, setMonth] = useState(limitToText(config?.month));
  const [session, setSession] = useState(limitToText(config?.session));
  const [verified, setVerified] = useState(defaultsToText(config?.verified_person));
  const [newcomer, setNewcomer] = useState(defaultsToText(config?.newcomer_person));
  const [maxSessions, setMaxSessions] = useState(countToText(config?.max_sessions));
  const [perPerson, setPerPerson] = useState(countToText(config?.max_sessions_per_person));
  const [newPerDay, setNewPerDay] = useState(countToText(config?.max_new_requesters_per_day));
  const [reason, setReason] = useState("");
  const [error, setError] = useState<unknown>(null);
  const [notice, setNotice] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);

  const save = async () => {
    const bad: string[] = [];
    const body: OkbCompanyConfig & { reason: string } = {
      day: textToLimit(day, "日", bad),
      month: textToLimit(month, "月", bad),
      session: isEmptyLimit(session) ? null : textToLimit(session, "セッション", bad),
      verified_person: textToDefaults(verified, "確認済みの人", bad),
      newcomer_person: textToDefaults(newcomer, "新しい依頼者", bad),
      max_sessions: textToCount(maxSessions, "同時セッション数", bad),
      max_sessions_per_person: textToCount(perPerson, "人ごとの同時セッション数", bad),
      max_new_requesters_per_day: textToCount(newPerDay, "1 日に新しく作る依頼者", bad),
      reason: reason.trim(),
    };
    if (bad.length > 0) {
      setError(new Error(`読めない値があります: ${bad.join("、")}`));
      return;
    }
    setBusy(true);
    try {
      await client.putCompany(company.company_id, body);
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
    <div className="space-y-3 rounded bg-muted/40 p-2">
      <div className="flex flex-wrap gap-3">
        <LimitFields label="会社の日" value={day} onChange={setDay} />
        <LimitFields label="会社の月" hint={company.head_office ? undefined : "USD は必須"} value={month} onChange={setMonth} />
        <LimitFields label="1 セッション" value={session} onChange={setSession} />
      </div>
      <div className="flex flex-wrap gap-3">
        <LimitFields label="確認済みの人の日" value={verified.day} onChange={(next) => setVerified({ ...verified, day: next })} />
        <LimitFields label="確認済みの人の月" value={verified.month} onChange={(next) => setVerified({ ...verified, month: next })} />
        <LimitFields label="新しい依頼者の日" value={newcomer.day} onChange={(next) => setNewcomer({ ...newcomer, day: next })} />
        <LimitFields label="新しい依頼者の月" value={newcomer.month} onChange={(next) => setNewcomer({ ...newcomer, month: next })} />
      </div>
      <div className="flex flex-wrap gap-3">
        <CountField label="同時セッション数" value={maxSessions} onChange={setMaxSessions} />
        <CountField label="人ごとの同時セッション数" value={perPerson} onChange={setPerPerson} />
        <CountField label="1 日に新しく作る依頼者" value={newPerDay} onChange={setNewPerDay} />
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
