import { useState } from "react";
import { askAdminToken, readAdminToken } from "../../lib/admin-token.js";
import { dictionaryApi, KIND_LABEL, STATE_LABEL, type ProposalState } from "./dictionary-api.js";
import { ProposalReview } from "./ProposalReview.js";
import { useLoad } from "./useLoad.js";

const FILTERS: Array<[ProposalState | "all", string]> = [["pending", STATE_LABEL.pending], ["accepted", STATE_LABEL.accepted], ["rejected", STATE_LABEL.rejected], ["all", "全部"]];

/** 更新の提案の一覧。選んだ 1 件の差分を下に開く。 */
export function ProposalsPanel() {
  const [filter, setFilter] = useState<ProposalState | "all">("pending");
  const [selected, setSelected] = useState<string | null>(null);
  const [hasToken, setHasToken] = useState(() => readAdminToken() !== null);
  const list = useLoad(() => dictionaryApi.proposals(filter), filter);
  const proposals = list.data?.proposals ?? [];
  const unlock = () => {
    if (!askAdminToken()) return;
    setHasToken(true);
    list.reload();
  };
  return (
    <section aria-label="更新の提案" className="space-y-3">
      <div className="flex flex-wrap items-center gap-2 text-sm">
        <div role="group" aria-label="提案の状態" className="flex overflow-hidden rounded border border-border">
          {FILTERS.map(([value, label]) => (
            <button key={value} type="button" aria-pressed={filter === value} onClick={() => { setFilter(value); setSelected(null); }}
              className={`px-3 py-1 ${filter === value ? "bg-accent/15 text-accent" : "text-subtle hover:bg-muted"}`}>{label}</button>
          ))}
        </div>
        <button type="button" onClick={list.reload} disabled={list.loading} className="rounded border border-border px-2 py-1 text-subtle hover:text-text disabled:opacity-50">更新</button>
        <button type="button" onClick={unlock} className="rounded border border-border px-2 py-1 text-subtle hover:text-text">{hasToken ? "管理トークンを入れ直す" : "管理トークンを入れる"}</button>
      </div>
      <p className="text-xs text-subtle">提案は、管理者には全部、出した本人には自分の分だけが見えます。採用するか断るかは管理トークンで決めます。</p>
      {list.error && <p role="alert" className="text-sm text-warn">{list.error}</p>}
      {!list.data && !list.error && <p role="status" className="text-sm text-subtle">読み込み中…</p>}
      {list.data && proposals.length === 0 && <p className="text-sm text-subtle">見られる提案はありません。</p>}
      <ul className="space-y-2">
        {proposals.map((proposal) => {
          const open = selected === proposal.id;
          return (
            <li key={proposal.id} className={`rounded border ${open ? "border-accent" : "border-border"} bg-surface`}>
              <button type="button" aria-expanded={open} onClick={() => setSelected(open ? null : proposal.id)} className="w-full space-y-1 px-3 py-2 text-left text-sm hover:bg-muted/50">
                <span className="flex flex-wrap items-center gap-2">
                  <span className="rounded bg-muted px-1.5 py-0.5 text-xs">{KIND_LABEL[proposal.kind] ?? proposal.kind}</span>
                  <strong className="break-all">{proposal.key}</strong>
                  <span className="text-xs text-subtle">{proposal.baseVersion === null ? "新しく作る" : "直す"} · {STATE_LABEL[proposal.state]}</span>
                  {proposal.outdated && <span className="rounded bg-warn/20 px-1.5 py-0.5 text-xs text-warn">古い版への提案</span>}
                </span>
                <span className="block break-words text-subtle">{proposal.reason}</span>
                <span className="block text-xs text-subtle">拠点 {proposal.siteId} · {new Date(proposal.proposedAt).toLocaleString("ja-JP")}</span>
              </button>
              {open && <ProposalReview id={proposal.id} onDecided={() => { setSelected(null); list.reload(); }} onStale={list.reload} />}
            </li>
          );
        })}
      </ul>
    </section>
  );
}
