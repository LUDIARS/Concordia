/**
 * 本人から残りを聞かれた持ち主が、 その人の行を ID で探す (spec/feature/org-key-budget.md §7.2・§12 の D7)。
 *
 * - 当面は持ち主が WebUI で見て伝える (D7)。 見つかった行は PersonCard で出し、 その「本人へ伝える文」(割合だけ) を伝える。
 * - ID は POST の本文でだけ送り、 探したら入力欄を空にする。 画面・URL・管理の記録には ID を残さない (CC-OKB-INV-07)。
 */
import { useState } from "react";
import type { OkbLink, OkbPerson, OrgBudgetClient } from "../../lib/org-budget-api.js";
import { describeLookup } from "../../lib/org-budget-format.js";
import { PersonCard } from "./PersonCard.js";
import { ErrorBox, primaryButton } from "./parts.js";

type Platform = OkbLink["platform"];

export function PersonLookup({ client, companyName, onChanged }: {
  client: OrgBudgetClient;
  companyName: (id: string) => string;
  onChanged: () => void;
}) {
  const [platform, setPlatform] = useState<Platform>("discord");
  const [requesterId, setRequesterId] = useState("");
  const [result, setResult] = useState<{ people: OkbPerson[]; summary: string } | null>(null);
  const [error, setError] = useState<unknown>(null);
  const [busy, setBusy] = useState(false);

  const search = async () => {
    const id = requesterId.trim();
    if (!id) return;
    setBusy(true);
    try {
      const found = await client.lookupPeople({ platform, requester_id: id });
      setResult({ people: found.people, summary: describeLookup(found.people.length, found.missing_versions) });
      setError(null);
    } catch (e) {
      setResult(null);
      setError(e);
    } finally {
      // 探し終えたら ID を画面に残さない。
      setRequesterId("");
      setBusy(false);
    }
  };

  // 見つけた行を変えたら、 一覧を読み直し、 探した結果は閉じる (ID はもう持っていないので、 新しい値はもう一度探して見る)。
  const changed = () => {
    onChanged();
    setResult({ people: [], summary: "変更しました。新しい値は下の一覧か、もう一度探して確かめてください。" });
  };

  return (
    <div className="space-y-2 rounded bg-muted/40 p-2" data-testid="person-lookup">
      <h3 className="font-medium text-sm">ID で探す</h3>
      <p className="text-[11px] text-subtle">
        本人から残りを聞かれたら、その人の Discord か Slack の ID で行を探し、「本人へ伝える文」を伝えてください。
        ID は Cc の中で HMAC にして照らし合わせるだけで、保存も記録もしません。
      </p>
      <form className="flex flex-wrap items-end gap-2" onSubmit={(e) => { e.preventDefault(); void search(); }}>
        <label className="space-y-1">
          <span className="text-[11px] text-subtle block">プラットフォーム</span>
          <select className="foundation-form text-sm" aria-label="プラットフォーム" value={platform} onChange={(e) => setPlatform(e.target.value as Platform)}>
            <option value="discord">Discord</option>
            <option value="slack">Slack</option>
          </select>
        </label>
        <label className="space-y-1">
          <span className="text-[11px] text-subtle block">ID</span>
          <input className="foundation-form text-sm w-64" aria-label="依頼者の ID" autoComplete="off" spellCheck={false} maxLength={64}
            value={requesterId} onChange={(e) => setRequesterId(e.target.value)} />
        </label>
        <button type="submit" className={primaryButton} disabled={busy || requesterId.trim() === ""}>探す</button>
      </form>
      <ErrorBox error={error} />
      {result && <div className="text-xs" role="status">{result.summary}</div>}
      {result?.people.map((person) => (
        <PersonCard key={person.id} person={person} client={client} companyName={companyName(person.company_id)} onChanged={changed} />
      ))}
    </div>
  );
}
