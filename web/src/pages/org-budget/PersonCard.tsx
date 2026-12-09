/**
 * 人の行 1 つ (spec/feature/org-key-budget.md §5.2・§7.1・§7.2)。
 *
 * - 新しい依頼者か確認済みかを示し、 確認済みへ上げる (戻す) 操作を置く。
 * - 人ごとの上書き (日・月・セッション)。 空欄の期間は会社の既定のまま。 全部空欄で保存すると上書きを外す。
 * - 使用は割合で大きく見せ (D7)、 本人へ伝える文を添える。 金額は持ち主の確認用に小さく添える。
 * - ひも付け (platform と鍵の版だけ。 生の ID は出さない) と、 1 つを新しい行へ分ける操作。
 */
import { useEffect, useState } from "react";
import type { OkbLink, OkbPerson, OrgBudgetClient } from "../../lib/org-budget-api.js";
import { fmtLimit, fmtTime, percentOf, remainingMessage, usageRatio, usedOf } from "../../lib/org-budget-format.js";
import { isEmptyLimit, limitToText, textToLimit, type LimitText } from "./limit-form.js";
import { ErrorBox, LimitFields, Notice, primaryButton, ReasonField, secondaryButton, UsageMeter } from "./parts.js";

export const personLabel = (person: OkbPerson): string => person.display_name || `(表示名なし) ${person.id}`;

export function PersonCard({ person, client, companyName, onChanged }: {
  person: OkbPerson;
  client: OrgBudgetClient;
  companyName: string;
  onChanged: () => void;
}) {
  const [editing, setEditing] = useState(false);
  const [linksOpen, setLinksOpen] = useState(false);
  const [error, setError] = useState<unknown>(null);
  const [notice, setNotice] = useState<string | null>(null);

  const dayPercent = percentOf(usageRatio(usedOf(person.usage.day), person.limits.day));
  const monthPercent = percentOf(usageRatio(usedOf(person.usage.month), person.limits.month));
  const message = remainingMessage(dayPercent, monthPercent);

  const setVerified = async (verified: boolean) => {
    const question = verified
      ? `「${personLabel(person)}」を確認済みにします。会社の確認済みの既定の上限へ上がります。よろしいですか?`
      : `「${personLabel(person)}」を新しい依頼者に戻します。低い既定の上限へ下がります。よろしいですか?`;
    if (!window.confirm(question)) return;
    try {
      await client.putPersonLimits(person.id, { verified, reason: verified ? "確認済みにした" : "新しい依頼者に戻した" });
      setError(null);
      setNotice(verified ? "確認済みにしました" : "新しい依頼者に戻しました");
      onChanged();
    } catch (e) {
      setError(e);
      setNotice(null);
    }
  };

  return (
    <article className="border-t border-border pt-3 space-y-2" data-testid={`person-${person.id}`}>
      <div className="flex flex-wrap items-center gap-2">
        <span className="font-medium">{personLabel(person)}</span>
        <span className="text-[11px] text-subtle">{companyName}</span>
        {person.verified
          ? <span className="text-[11px] rounded px-1.5 py-0.5 bg-accent/15 text-accent">確認済み</span>
          : <span className="text-[11px] rounded px-1.5 py-0.5 bg-warn/20 text-warn">新しい依頼者</span>}
        {person.override && <span className="text-[11px] rounded px-1.5 py-0.5 border border-border text-subtle">上書きあり</span>}
        <span className="text-[11px] text-subtle">ひも付け {person.link_count}</span>
        <span className="text-[11px] text-subtle">最終利用 {fmtTime(person.last_used_at)}</span>
      </div>
      <div className="flex flex-wrap items-start gap-4">
        <UsageMeter label="今日" usage={person.usage.day} limit={person.limits.day} />
        <UsageMeter label="今月" usage={person.usage.month} limit={person.limits.month} />
        <div className="text-[11px] text-subtle space-y-0.5">
          <div>日 {fmtLimit(person.limits.day)} / 月 {fmtLimit(person.limits.month)}</div>
          <div>1 セッション {fmtLimit(person.limits.session)}</div>
        </div>
      </div>
      <div className="flex flex-wrap items-center gap-2 text-xs">
        <span className="text-subtle">本人へ伝える文:</span>
        <span className="select-all rounded bg-muted px-2 py-0.5" data-testid="remaining-message">{message}</span>
      </div>
      <div className="flex flex-wrap items-center gap-2">
        {person.verified
          ? <button type="button" className={secondaryButton} onClick={() => void setVerified(false)}>新しい依頼者に戻す</button>
          : <button type="button" className={primaryButton} onClick={() => void setVerified(true)}>確認済みにする</button>}
        <button type="button" className={secondaryButton} onClick={() => setEditing(!editing)}>{editing ? "上書きを閉じる" : "上書き・表示名"}</button>
        <button type="button" className={secondaryButton} onClick={() => setLinksOpen(!linksOpen)}>{linksOpen ? "ひも付けを閉じる" : "ひも付け"}</button>
        <Notice text={notice} />
      </div>
      <ErrorBox error={error} />
      {editing && <OverrideForm person={person} client={client} onSaved={() => { setEditing(false); onChanged(); }} />}
      {linksOpen && <LinkList person={person} client={client} onChanged={onChanged} />}
    </article>
  );
}

function OverrideForm({ person, client, onSaved }: { person: OkbPerson; client: OrgBudgetClient; onSaved: () => void }) {
  const [displayName, setDisplayName] = useState(person.display_name);
  const [day, setDay] = useState<LimitText>(limitToText(person.override?.day));
  const [month, setMonth] = useState<LimitText>(limitToText(person.override?.month));
  const [session, setSession] = useState<LimitText>(limitToText(person.override?.session));
  const [reason, setReason] = useState("");
  const [error, setError] = useState<unknown>(null);

  const save = async () => {
    const bad: string[] = [];
    const override: Partial<Record<"day" | "month" | "session", ReturnType<typeof textToLimit>>> = {};
    if (!isEmptyLimit(day)) override.day = textToLimit(day, "日", bad);
    if (!isEmptyLimit(month)) override.month = textToLimit(month, "月", bad);
    if (!isEmptyLimit(session)) override.session = textToLimit(session, "セッション", bad);
    if (bad.length > 0) {
      setError(new Error(`読めない値があります: ${bad.join("、")}`));
      return;
    }
    try {
      await client.putPersonLimits(person.id, {
        override: Object.keys(override).length === 0 ? null : override,
        display_name: displayName.trim(),
        reason: reason.trim(),
      });
      setError(null);
      onSaved();
    } catch (e) {
      setError(e);
    }
  };

  return (
    <div className="space-y-2 rounded bg-muted/40 p-2">
      <label className="space-y-1 block">
        <span className="text-[11px] text-subtle block">表示名 (持ち主が付ける。名前で行をまとめることはしません)</span>
        <input className="foundation-form text-sm w-64" aria-label="表示名" maxLength={100} value={displayName} onChange={(e) => setDisplayName(e.target.value)} />
      </label>
      <p className="text-[11px] text-subtle">空欄の期間は会社の既定のまま。全部空欄で保存すると上書きを外します。</p>
      <div className="flex flex-wrap gap-3">
        <LimitFields label="上書きの日" value={day} onChange={setDay} />
        <LimitFields label="上書きの月" value={month} onChange={setMonth} />
        <LimitFields label="上書きのセッション" value={session} onChange={setSession} />
      </div>
      <div className="flex flex-wrap items-end gap-2">
        <ReasonField value={reason} onChange={setReason} />
        <button type="button" className={primaryButton} onClick={() => void save()}>上書きを保存</button>
      </div>
      <ErrorBox error={error} />
    </div>
  );
}

function LinkList({ person, client, onChanged }: { person: OkbPerson; client: OrgBudgetClient; onChanged: () => void }) {
  const [links, setLinks] = useState<OkbLink[] | null>(null);
  const [error, setError] = useState<unknown>(null);
  const [notice, setNotice] = useState<string | null>(null);

  const load = async () => {
    try {
      setLinks((await client.personLinks(person.id)).links);
      setError(null);
    } catch (e) {
      setError(e);
    }
  };
  useEffect(() => { void load(); }, [client, person.id]);

  const split = async (link: OkbLink) => {
    if (!window.confirm(`この ${link.platform} のひも付けを新しい行へ分けます。分けた行は新しい依頼者の低い既定で始まります。よろしいですか?`)) return;
    try {
      await client.splitLink(person.id, link.id, "ひも付けを分けた");
      setNotice("分けました");
      await load();
      onChanged();
    } catch (e) {
      setError(e);
      setNotice(null);
    }
  };

  return (
    <div className="space-y-1 rounded bg-muted/40 p-2">
      <p className="text-[11px] text-subtle">プラットフォームと鍵の版だけを示します (ID は HMAC で持ち、画面には出しません)。</p>
      {links?.length === 0 && <div className="text-xs text-subtle">ひも付けはありません。</div>}
      {links && links.length > 0 && (
        <table className="text-xs">
          <thead className="text-subtle text-left"><tr><th className="pr-3">プラットフォーム</th><th className="pr-3">鍵の版</th><th className="pr-3">ひも付けた日時</th><th /></tr></thead>
          <tbody>
            {links.map((link) => (
              <tr key={link.id} className="border-t border-border">
                <td className="pr-3">{link.platform}</td>
                <td className="pr-3">v{link.key_version}</td>
                <td className="pr-3">{fmtTime(link.created_at)}</td>
                <td>
                  <button type="button" className={secondaryButton} disabled={links.length <= 1}
                    title={links.length <= 1 ? "最後のひも付けは分けられません" : undefined} onClick={() => void split(link)}>
                    新しい行へ分ける
                  </button>
                </td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
      <Notice text={notice} />
      <ErrorBox error={error} />
    </div>
  );
}
