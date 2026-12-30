import { useState } from "react";
import { api, type AutoLoopClaim, type AutoLoopSite } from "../../../api.js";

const time = (iso: string): string => new Date(iso).toLocaleString("ja-JP", { timeZone: "Asia/Tokyo", month: "numeric", day: "numeric", hour: "2-digit", minute: "2-digit" });

/** 結果の分からない作業。 前の Nexus がまだ動かしているかもしれないので、 空ける前に必ず確かめる。 */
const CONFIRM = "この作業を空けると、ほかの Nexus が始められるようになります。前の Nexus が動いていないことを確かめましたか？";

function siteState(site: AutoLoopSite): string {
  if (site.state === "unknown") return `不明 (${time(site.receivedAt)} から報告なし)`;
  if (site.running) return `ON (処理中 ${site.slots.used} / ${site.slots.limit} 件${site.stampede ? "・スタンピード" : ""})`;
  return `OFF${site.stopReasons.length > 0 ? `: ${site.stopReasons.map(reason => reason.text).join(" ")}` : ""}`;
}

/**
 * 各自の Nexus から届いた状況と、 持っている作業 (C++ 版だけ)。
 *
 * @implements spec/feature/auto-loop-cc.md — 見せる物・結果が分からない作業
 */
export function AutoLoopSites({ sites, claims }: { sites: AutoLoopSite[]; claims: AutoLoopClaim[] }) {
  const [released, setReleased] = useState<string[]>([]);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const names = new Map(sites.map(site => [site.siteId, site.siteName ?? site.siteId]));
  const key = (claim: AutoLoopClaim): string => `${claim.siteId}/${claim.claimId}`;
  const open = claims.filter(claim => !released.includes(key(claim)));

  async function release(claim: AutoLoopClaim) {
    if (!window.confirm(CONFIRM)) return;
    setBusy(true);
    setError(null);
    try {
      await api.releaseAutoLoopClaim(claim.siteId, claim.claimId);
      setReleased(current => [...current, key(claim)]);
    } catch {
      setError(`${claim.reference} を空けられませんでした。`);
    } finally {
      setBusy(false);
    }
  }

  return <>
    <section className="space-y-1.5 rounded-md border border-border p-3" aria-label="Nexus ごとの状況">
      <h3 className="text-sm font-medium">Nexus ごとの状況</h3>
      {sites.length === 0 && <p className="text-sm text-muted-foreground">状況を知らせている Nexus はありません。</p>}
      <ul className="space-y-1 text-sm">
        {sites.map(site => <li key={site.siteId}>{names.get(site.siteId)}: {siteState(site)}</li>)}
      </ul>
    </section>
    <section className="space-y-1.5 rounded-md border border-border p-3" aria-label="持っている作業">
      <h3 className="text-sm font-medium">持っている作業</h3>
      {error && <p role="alert" className="text-sm text-destructive">{error}</p>}
      {open.length === 0 && <p className="text-sm text-muted-foreground">持っている作業はありません。</p>}
      <ul className="space-y-1.5 text-sm">
        {open.map(claim => <li key={key(claim)} className="flex flex-wrap items-center justify-between gap-2">
          <span>[{claim.project}] {claim.reference} — {names.get(claim.siteId) ?? claim.siteId}、{time(claim.claimedAt)} から{claim.state === "unknown" ? "。結果が分かりません" : ""}</span>
          {claim.releasable && <button type="button" disabled={busy} onClick={() => void release(claim)}
            className="rounded-md border border-border px-2 py-1 text-xs">この作業を空ける</button>}
        </li>)}
      </ul>
    </section>
  </>;
}
