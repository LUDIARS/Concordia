import { useRef, useState } from "react";
import { isDeliveryUncertain } from "../../lib/cc-request.js";
import { blockedText, dictionaryApi, dictionaryError, KIND_LABEL, STATE_LABEL, type ProposalDetail } from "./dictionary-api.js";
import { useLoad } from "./useLoad.js";

const LINE_STYLE = { same: "text-subtle", add: "bg-ok/10 text-ok", remove: "bg-danger/10 text-danger" } as const;
const LINE_MARK = { same: " ", add: "+", remove: "-" } as const;
const MAX_NOTE = 2_000;

/** 提案の中身は人や AI が書いた文なので、そのままの文字として見せる。 */
function ProposalBody({ proposal }: { proposal: ProposalDetail }) {
  const { diff } = proposal;
  if (!diff) {
    return proposal.content
      ? <pre aria-label="提案の中身" className="max-h-[60dvh] overflow-auto whitespace-pre-wrap break-words rounded border border-border bg-bg p-2 text-xs">{proposal.content}</pre>
      : <p className="text-sm text-subtle">中身は、決まった時に消してあります。</p>;
  }
  return <>
    <p className="text-xs text-subtle">
      今の辞書との差: {diff.added} 行足す・{diff.removed} 行消す{diff.coarse && " (変わった所が大きいので、まとめて比べています)"}
    </p>
    <div role="region" aria-label="今の辞書との差分" tabIndex={0} className="max-h-[60dvh] overflow-auto rounded border border-border bg-bg p-2 font-mono text-xs">
      {diff.lines.map((line, index) => (
        <div key={index} data-op={line.op} className={`whitespace-pre-wrap break-words ${LINE_STYLE[line.op]}`}>
          <span aria-hidden="true" className="select-none">{LINE_MARK[line.op]} </span>{line.text}
        </div>
      ))}
    </div>
  </>;
}

export function ProposalReview({ id, onDecided, onStale }: { id: string; onDecided: () => void; onStale: () => void }) {
  const detail = useLoad(() => dictionaryApi.proposal(id), id);
  const [actor, setActor] = useState("");
  const [note, setNote] = useState("");
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const lock = useRef(false);
  const proposal = detail.data?.proposal;

  const decide = async (accept: boolean) => {
    if (!proposal || lock.current) return;
    const name = `${KIND_LABEL[proposal.kind] ?? proposal.kind}「${proposal.key}」`;
    if (accept && !window.confirm(`${name}を採用しますか？ 組織の辞書の新しい版になり、ほかの人にも配られます。`)) return;
    lock.current = true;
    setBusy(true);
    setError(null);
    try {
      await (accept ? dictionaryApi.accept(id, actor.trim(), note.trim()) : dictionaryApi.reject(id, actor.trim(), note.trim()));
      onDecided();
    } catch (cause) {
      setError(isDeliveryUncertain(cause) ? "決まったか分かりません。一覧を読み直して確かめてください。" : dictionaryError(cause));
      detail.reload();
      onStale();
    } finally {
      lock.current = false;
      setBusy(false);
    }
  };

  return (
    <div className="space-y-3 border-t border-border p-3">
      {detail.error && <p role="alert" className="text-sm text-warn">{detail.error}</p>}
      {!proposal && !detail.error && <p role="status" className="text-sm text-subtle">読み込み中…</p>}
      {proposal && <ProposalBody proposal={proposal} />}
      {proposal?.state === "pending" && (
        <div className="space-y-2 text-sm">
          {proposal.blockedBy && <p role="status" className="text-warn">{blockedText(proposal.blockedBy)}</p>}
          <div className="flex flex-wrap gap-2">
            <label className="text-xs text-subtle">決めた人 (サインインしていれば空でよい)
              <input aria-label="決めた人" value={actor} maxLength={100} disabled={busy} onChange={(event) => setActor(event.target.value)} className="mt-1 block rounded border border-border bg-bg px-2 py-1 text-sm text-text" />
            </label>
            <label className="min-w-0 flex-1 text-xs text-subtle">ひとこと (断るときは理由が要ります。出した人に届きます)
              <input aria-label="ひとこと" value={note} maxLength={MAX_NOTE} disabled={busy} onChange={(event) => setNote(event.target.value)} className="mt-1 block w-full rounded border border-border bg-bg px-2 py-1 text-sm text-text" />
            </label>
          </div>
          <div className="flex gap-2">
            <button type="button" disabled={busy || proposal.blockedBy !== null} onClick={() => void decide(true)} className="rounded bg-accent px-3 py-1 text-white disabled:opacity-50">採用する</button>
            <button type="button" disabled={busy || !note.trim()} onClick={() => void decide(false)} className="rounded border border-danger/60 px-3 py-1 text-danger disabled:opacity-50">断る</button>
          </div>
        </div>
      )}
      {proposal && proposal.state !== "pending" && (
        <p className="break-words text-sm text-subtle">
          {STATE_LABEL[proposal.state]}{proposal.decidedBy && ` · ${proposal.decidedBy}`}{proposal.decidedAt && ` · ${new Date(proposal.decidedAt).toLocaleString("ja-JP")}`}{proposal.note && ` · ${proposal.note}`}
        </p>
      )}
      {error && <p role="alert" className="text-sm text-danger">{error}</p>}
    </div>
  );
}
