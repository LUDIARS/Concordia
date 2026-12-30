/**
 * 各自の Nexus の設定のうち、認めるまで効かない変更を全部見せて、「認める」「断る」を選ぶ欄。
 * 管制カード (1 つの拠点だけ) と、設定の画面 (全部の拠点と、取り消し) で同じ物を使う。
 *
 * @implements spec/feature/nexus-cc-settings.md — 人が見て認める
 */
import { useRef, useState } from "react";
import { useVisiblePolling } from "../../hooks/useVisiblePolling.js";
import { explainError, isDeliveryUncertain } from "../../lib/cc-request.js";
import { NEXUS_SETTINGS_ERRORS, nexusSettingsApi, type NexusSettingsSite } from "./nexus-settings-api.js";

const POLL_MS = 15_000;
const time = (iso: string) => new Date(iso).toLocaleString("ja-JP", { timeZone: "Asia/Tokyo", month: "numeric", day: "numeric", hour: "2-digit", minute: "2-digit" });

function Lines({ title, lines }: { title: string; lines: string[] }) {
  if (lines.length === 0) return null;
  return <div>
    <p className="text-xs text-subtle">{title}</p>
    <ul className="list-disc space-y-0.5 pl-5">{lines.map((line) => <li key={line} className="break-all">{line}</li>)}</ul>
  </div>;
}

function Site({ site, full, busy, act }: { site: NexusSettingsSite; full: boolean; busy: boolean; act: (action: "approve" | "decline" | "revoke", site: NexusSettingsSite) => void }) {
  const { request } = site;
  return <section aria-label={`${site.siteName} の設定`} className="space-y-2 rounded border border-border bg-surface/40 p-2 text-sm">
    {full && <h3 className="font-medium">{site.siteName}</h3>}
    {request && <>
      <p>{request.state === "declined" ? "断ったか、取り消した変更です。同じ物を、ここから認められます。" : `${time(request.since)} から、認めを待っています。認めるまで効きません。`}</p>
      <Lines title="認めると、足される物" lines={request.added} />
      <Lines title="認めると、外れる物" lines={request.removed} />
      {site.canDecide
        ? <div className="flex flex-wrap gap-2">
          <button type="button" disabled={busy} onClick={() => act("approve", site)} className="rounded bg-accent px-3 py-1 text-white disabled:opacity-50">認める</button>
          {request.state === "waiting" && <button type="button" disabled={busy} onClick={() => act("decline", site)} className="rounded border border-border px-3 py-1 hover:bg-muted disabled:opacity-50">断る</button>}
        </div>
        : <p className="text-xs text-subtle">{site.ownerUserId ? NEXUS_SETTINGS_ERRORS.owner_only : "この Nexus の持ち主が Cc に登録されていないので、だれも認められません。"}</p>}
      <p className="text-xs text-subtle">一部だけを認めることはできません。減らしたいときは、Nexus の設定ファイルを直してください。</p>
    </>}
    {full && !request && <p className="text-subtle">待っている変更はありません。</p>}
    {full && <Lines title={`いま認めている物${site.approvedAt ? ` (${time(site.approvedAt)} に認めた一覧から)` : ""}`} lines={site.approved} />}
    {full && site.approved.length > 0 && <button type="button" disabled={busy} onClick={() => act("revoke", site)} className="rounded border border-border px-2 py-1 text-xs disabled:opacity-50">認めた分を全部取り消す</button>}
  </section>;
}

/** `siteId` を渡すとその拠点の待っている変更だけ、渡さなければ全部の拠点。 */
export function NexusSettings({ siteId, onChanged }: { siteId?: string; onChanged?: () => void }) {
  const [sites, setSites] = useState<NexusSettingsSite[] | null>(null);
  const [enabled, setEnabled] = useState(true);
  const [busy, setBusy] = useState(false);
  const [notice, setNotice] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const lock = useRef(false);

  const reload = useVisiblePolling(async (signal) => {
    try {
      const next = await nexusSettingsApi.list(signal);
      // 選んでいる途中の画面を、読み直しで差し替えない
      if (!lock.current) {
        setSites(next.sites);
        setEnabled(next.enabled);
      }
    } catch (cause) {
      if (!signal.aborted) setError(explainError(cause, NEXUS_SETTINGS_ERRORS));
    }
    return POLL_MS;
  });

  const act = async (action: "approve" | "decline" | "revoke", site: NexusSettingsSite) => {
    if (lock.current) return;
    if (action === "revoke" && !window.confirm(`${site.siteName} の、認めた分を全部取り消します。動いている作業は止まりません。よいですか？`)) return;
    lock.current = true;
    setBusy(true);
    setError(null);
    setNotice(null);
    try {
      // 送るのは、いま画面に出ている変更の名前だけ。中身が変わっていれば、サーバーが断る
      await (action === "revoke" ? nexusSettingsApi.revoke(site) : nexusSettingsApi.decide(site.siteId, action, site.request!.requestId));
      setNotice(action === "approve" ? "認めました。Nexus が次に設定を送ったときから効きます。" : action === "decline" ? "断りました。" : "取り消しました。");
      onChanged?.();
    } catch (cause) {
      setError(isDeliveryUncertain(cause) ? "選んだことが届いたか分かりません。下の表示が新しくなるのを待って、確かめてください。" : explainError(cause, NEXUS_SETTINGS_ERRORS));
    } finally {
      lock.current = false;
      setBusy(false);
      reload();
    }
  };

  const shown = siteId === undefined ? sites : sites?.filter((site) => site.siteId === siteId && site.request?.state === "waiting");
  return <div className="space-y-3">
    {!enabled && <p className="text-sm">{NEXUS_SETTINGS_ERRORS.nexus_settings_disabled}</p>}
    {!sites && !error && <p role="status" className="text-sm">読み込み中</p>}
    {siteId === undefined && sites?.length === 0 && <p className="text-sm text-subtle">見られる Nexus はありません。</p>}
    {shown?.map((site) => <Site key={site.siteId} site={site} full={siteId === undefined} busy={busy} act={(action, target) => void act(action, target)} />)}
    {notice && <p role="status" className="text-xs text-ok">{notice}</p>}
    {error && <p role="alert" className="text-xs text-danger">{error}</p>}
  </div>;
}
