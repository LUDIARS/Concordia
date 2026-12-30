import { useMemo, useState } from "react";
import { askAdminToken, readAdminToken } from "../../lib/admin-token.js";
import { dictionaryApi, INSTALL_LABEL, KIND_LABEL, type DictionaryItem, type SiteInstalls } from "./dictionary-api.js";
import { useLoad } from "./useLoad.js";

type SiteState = { site: string; state: string };

/** ある物について、拠点ごとにどの版かを言葉にする。 */
export function siteStates(item: Pick<DictionaryItem, "kind" | "name">, sites: SiteInstalls[]): SiteState[] {
  return sites.flatMap((site) => {
    const found = site.items.find((entry) => entry.kind === item.kind && entry.name === item.name);
    if (!found) return [];
    const version = found.installed_version !== null ? `版 ${found.installed_version}` : found.declined_version !== null ? `版 ${found.declined_version}` : "";
    const reason = found.declined_reason && found.state === "declined" ? ` (${found.declined_reason})` : "";
    return [{ site: site.name ?? site.site_id, state: `${INSTALL_LABEL[found.state] ?? found.state}${version && ` · ${version}`}${reason}` }];
  });
}

/** 配っている物の最新の版と、だれ (拠点) がどの版を入れているか。読むだけ。 */
export function VersionsPanel() {
  const data = useLoad(async () => {
    const [items, installs] = await Promise.all([dictionaryApi.items(), dictionaryApi.installs()]);
    return { ...items, ...installs };
  }, "versions");
  const [kind, setKind] = useState("");
  const [open, setOpen] = useState<string | null>(null);
  const kinds = useMemo(() => [...new Set(data.data?.items.map((item) => item.kind))], [data.data]);
  const items = data.data?.items.filter((item) => !kind || item.kind === kind) ?? [];
  return (
    <section aria-label="配っている版" className="space-y-3">
      <div className="flex flex-wrap items-center gap-2 text-sm">
        <label>種類 <select aria-label="種類" value={kind} onChange={(event) => setKind(event.target.value)} className="rounded border border-border bg-surface p-1">
          <option value="">全部</option>{kinds.map((value) => <option key={value} value={value}>{KIND_LABEL[value] ?? value}</option>)}
        </select></label>
        <button type="button" onClick={data.reload} disabled={data.loading} className="rounded border border-border px-2 py-1 text-subtle hover:text-text disabled:opacity-50">更新</button>
        {data.error && readAdminToken() === null && (
          <button type="button" onClick={() => { if (askAdminToken()) data.reload(); }} className="rounded border border-border px-2 py-1 text-subtle hover:text-text">管理トークンを入れる</button>
        )}
      </div>
      <p className="text-xs text-subtle">入れるかどうかは各自が決めます。編集は「Skills」「ルール」「マニュアル」の画面でします。</p>
      {data.error && <p role="alert" className="text-sm text-warn">{data.error}</p>}
      {!data.data && !data.error && <p role="status" className="text-sm text-subtle">読み込み中…</p>}
      {data.data && items.length === 0 && <p className="text-sm text-subtle">配っている物はありません。</p>}
      {!!data.data?.withheld.length && (
        <p role="status" className="text-sm text-warn">鍵の形が入っているので配っていない物: {data.data.withheld.map((item) => item.name).join("、")}</p>
      )}
      <ul className="space-y-2">
        {items.map((item) => {
          const key = `${item.kind}/${item.name}`;
          const states = open === key ? siteStates(item, data.data?.sites ?? []) : [];
          return (
            <li key={key} className="rounded border border-border bg-surface text-sm">
              <button type="button" aria-expanded={open === key} onClick={() => setOpen(open === key ? null : key)} className="flex w-full flex-wrap items-center gap-2 px-3 py-2 text-left hover:bg-muted/50">
                <span className="rounded bg-muted px-1.5 py-0.5 text-xs">{KIND_LABEL[item.kind] ?? item.kind}</span>
                <span className="min-w-0 flex-1 break-words"><strong>{item.title || item.name}</strong> <span className="text-xs text-subtle">{item.name}</span></span>
                <span className="text-xs">版 {item.version}</span>
                <span className="text-xs text-ok">最新 {item.installs.current}</span>
                <span className={`text-xs ${item.installs.outdated ? "text-warn" : "text-subtle"}`}>古い版 {item.installs.outdated}</span>
              </button>
              {open === key && (
                <div className="space-y-1 border-t border-border px-3 py-2 text-xs">
                  {item.summary && <p className="text-subtle">{item.summary}</p>}
                  {states.length === 0 ? <p className="text-subtle">まだだれも返事をしていません。</p>
                    : <ul>{states.map((entry) => <li key={entry.site}>{entry.site}: {entry.state}</li>)}</ul>}
                </div>
              )}
            </li>
          );
        })}
      </ul>
      {!!data.data?.no_reply.length && (
        <p className="text-xs text-subtle">まだ何も返していない拠点: {data.data.no_reply.map((site) => site.name ?? site.site_id).join("、")}</p>
      )}
    </section>
  );
}
