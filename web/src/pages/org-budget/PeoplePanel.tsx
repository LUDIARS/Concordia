/**
 * 人の一覧 (spec/feature/org-key-budget.md §5.2・§7.1・§7.2)。 会社で絞り、 ページ送りする。 本人から聞かれたときは ID で探す (PersonLookup)。
 * 行ごとの操作は PersonCard、 行をまとめる操作はここに置く (同じ会社の行だけ。 Cc は自分ではまとめない)。
 */
import { useEffect, useMemo, useState } from "react";
import type { OkbCompany, OkbPerson, OrgBudgetClient } from "../../lib/org-budget-api.js";
import { PersonCard, personLabel } from "./PersonCard.js";
import { PersonLookup } from "./PersonLookup.js";
import { ErrorBox, Notice, Pager, Panel, primaryButton, ReasonField } from "./parts.js";

const PAGE_SIZE = 50;
const ALL = "";

export function PeoplePanel({ client, companies, companyName }: {
  client: OrgBudgetClient;
  companies: OkbCompany[];
  companyName: (id: string) => string;
}) {
  const [companyId, setCompanyId] = useState(ALL);
  const [offset, setOffset] = useState(0);
  const [people, setPeople] = useState<OkbPerson[]>([]);
  const [total, setTotal] = useState(0);
  const [error, setError] = useState<unknown>(null);
  const [revision, setRevision] = useState(0);

  useEffect(() => {
    let cancelled = false;
    client.people({ companyId: companyId || null, limit: PAGE_SIZE, offset })
      .then((page) => {
        if (cancelled) return;
        setPeople(page.people);
        setTotal(page.total);
        setError(null);
      })
      .catch((e) => { if (!cancelled) setError(e); });
    return () => { cancelled = true; };
  }, [client, companyId, offset, revision]);

  const reload = () => setRevision((value) => value + 1);

  return (
    <Panel
      title="人"
      description={(
        <>
          依頼者の行ごとの上限と使用。初めて来た依頼者は「新しい依頼者」の低い既定で始まり、確かめたら「確認済み」へ上げます。
          本人から残りを聞かれたら、「ID で探す」でその人の行を見つけ、「本人へ伝える文」(割合だけ。金額は伝えません) を伝えてください。
        </>
      )}
    >
      <PersonLookup client={client} companyName={companyName} onChanged={reload} />
      <div className="flex flex-wrap items-end gap-2">
        <label className="space-y-1">
          <span className="text-[11px] text-subtle block">会社</span>
          <select className="foundation-form text-sm" aria-label="会社で絞る" value={companyId}
            onChange={(e) => { setOffset(0); setCompanyId(e.target.value); }}>
            <option value={ALL}>すべての会社</option>
            {companies.map((company) => <option key={company.company_id} value={company.company_id}>{company.name}</option>)}
          </select>
        </label>
        <span className="ml-auto"><Pager total={total} offset={offset} pageSize={PAGE_SIZE} onChange={setOffset} unit="人" /></span>
      </div>
      <ErrorBox error={error} />
      {people.length === 0 && !error && <div className="text-xs text-subtle">人の行はまだありません。依頼が来るとここに並びます。</div>}
      {people.map((person) => (
        <PersonCard key={person.id} person={person} client={client} companyName={companyName(person.company_id)} onChanged={reload} />
      ))}
      {people.length > 1 && <MergeForm people={people} client={client} onMerged={reload} />}
    </Panel>
  );
}

/** 行をまとめる (from のひも付け・集計・台帳の枠を into へ移す)。 同じ会社の行だけを選べる。 */
function MergeForm({ people, client, onMerged }: { people: OkbPerson[]; client: OrgBudgetClient; onMerged: () => void }) {
  const [from, setFrom] = useState("");
  const [into, setInto] = useState("");
  const [reason, setReason] = useState("");
  const [error, setError] = useState<unknown>(null);
  const [notice, setNotice] = useState<string | null>(null);
  const source = people.find((person) => person.id === from) ?? null;
  const targets = useMemo(
    () => (source ? people.filter((person) => person.company_id === source.company_id && person.id !== source.id) : []),
    [people, source],
  );

  const merge = async () => {
    const target = targets.find((person) => person.id === into);
    if (!source || !target) return;
    if (!window.confirm(`「${personLabel(source)}」を「${personLabel(target)}」へまとめます。ひも付けと使用は「${personLabel(target)}」へ移り、元の行は無くなります。よろしいですか?`)) return;
    try {
      await client.merge({ from: source.id, into: target.id, reason: reason.trim() });
      setError(null);
      setNotice("まとめました");
      setFrom("");
      setInto("");
      setReason("");
      onMerged();
    } catch (e) {
      setError(e);
      setNotice(null);
    }
  };

  return (
    <div className="border-t border-border pt-3 space-y-2">
      <h3 className="font-medium text-sm">行をまとめる</h3>
      <p className="text-[11px] text-subtle">
        同じ人の Discord と Slack が別の行になっているときに、持ち主が確かめてまとめます。名前の一致では自動でまとめません。同じ会社の行だけをまとめられます。
      </p>
      <div className="flex flex-wrap items-end gap-2">
        <label className="space-y-1">
          <span className="text-[11px] text-subtle block">まとめる元</span>
          <select className="foundation-form text-sm" aria-label="まとめる元" value={from} onChange={(e) => { setFrom(e.target.value); setInto(""); }}>
            <option value="">選ぶ</option>
            {people.map((person) => <option key={person.id} value={person.id}>{personLabel(person)}</option>)}
          </select>
        </label>
        <label className="space-y-1">
          <span className="text-[11px] text-subtle block">まとめる先</span>
          <select className="foundation-form text-sm" aria-label="まとめる先" value={into} disabled={!source} onChange={(e) => setInto(e.target.value)}>
            <option value="">選ぶ</option>
            {targets.map((person) => <option key={person.id} value={person.id}>{personLabel(person)}</option>)}
          </select>
        </label>
        <ReasonField value={reason} onChange={setReason} />
        <button type="button" className={primaryButton} disabled={!source || !into} onClick={() => void merge()}>まとめる</button>
        <Notice text={notice} />
      </div>
      <ErrorBox error={error} />
    </div>
  );
}
