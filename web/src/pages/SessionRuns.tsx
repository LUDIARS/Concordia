import { useCallback, useEffect, useState } from "react";
import { useSearchParams } from "react-router-dom";

// クラウドや本社の PC に頼んだ仕事の様子と、 クラウドの Claude が書いた答えの文を読む画面。
// 答えは AI が書いた物で、 枝に書ける人なら書き替えられる。 命令・リンク・HTML として動かさず、 ただの文字で出す。
// @implements spec/feature/session-runs.md — 9.1 答えの文を読む

export type AnswerState =
  | { state: "kept" | "expired"; bytes: number; cut: boolean }
  | { state: "problem"; problem: string };
interface Place { ref: string; commit: string }
export interface Evidence extends Place { repository: string; files?: Place & { count: number } }
export interface RunRow {
  requestId: string;
  state: string;
  reason: string | null;
  workflow: { id: string; version: string };
  service: string;
  operation: string;
  target: string;
  createdAt: string;
  finishedAt: string | null;
  evidence: Evidence | null;
  answer: AnswerState | null;
}
export interface AnswerText { answer: { state: "kept"; bytes: number; cut: boolean; text: string }; evidence: Evidence | null }

const PATH = "/v1/admin/session-runs";
const STATES: Record<string, string> = {
  denied: "受けられなかった", reserved: "始まるのを待っている", launching: "始めている", claimed: "始まった", running: "動いている",
  succeeded: "終わった", failed: "できなかった", cancelled: "取り消した", expired: "期限が切れた", unknown: "結果が分からない",
};
const PROBLEMS: Record<string, string> = { not_text: "文字のファイルではありませんでした", unreadable: "読み取れませんでした" };
const ERRORS: Record<string, string> = {
  session_runs_disabled: "この Cc は、仕事を頼む機能を使わない設定です。",
  loopback_only: "組織の管理者だけが見られます。",
  human_only: "人だけが読めます。",
  request_not_found: "その仕事はありません。",
  answer_not_kept: "答えの文は残っていません。",
};

export async function readSessionRuns<T>(path: string): Promise<T> {
  const response = await fetch(PATH + path);
  const read = await response.json().catch(() => null) as (T & { error?: string }) | null;
  if (response.ok && read) return read;
  throw new Error(ERRORS[read?.error ?? ""] ?? `読めませんでした (${response.status}${read?.error ? ` ${read.error}` : ""})`);
}

const time = (iso: string): string => new Date(iso).toLocaleString("ja-JP");
const size = (bytes: number): string => (bytes < 1024 ? `${bytes} バイト` : `${Math.ceil(bytes / 1024).toLocaleString("ja-JP")} KB`);

function Where({ evidence }: { evidence: Evidence }) {
  const at = evidence.files ?? evidence;
  return <p className="text-subtle text-xs break-all">GitHub の場所: {evidence.repository} / {at.ref} / {at.commit}</p>;
}

function Answer({ id, read }: { id: string; read: typeof readSessionRuns }) {
  const [told, setTold] = useState<AnswerText | null>(null);
  const [error, setError] = useState<string | null>(null);
  useEffect(() => {
    let left = false;
    read<AnswerText>(`/requests/${encodeURIComponent(id)}/answer`)
      .then((value) => { if (!left) setTold(value); }, (e: unknown) => { if (!left) setError(e instanceof Error ? e.message : String(e)); });
    return () => { left = true; };
  }, [id, read]);
  if (error) return <div role="alert" className="text-danger text-sm">{error}</div>;
  if (!told) return <p className="text-subtle text-sm">読み込んでいます。</p>;
  return (
    <section aria-label="答え" className="space-y-2">
      <p className="text-subtle text-xs">クラウドの Claude が書いた文です。正しいかどうかは確かめていません。</p>
      {told.answer.cut && <p className="text-sm">長いので先頭だけです (全体は {size(told.answer.bytes)})。続きは GitHub にあります。</p>}
      {told.answer.text.trim() === ""
        ? <p className="text-sm">答えは空でした。</p>
        : <pre dir="auto" tabIndex={0} className="max-h-[70vh] overflow-auto whitespace-pre-wrap break-words rounded border border-border bg-surface p-3 font-sans text-sm">{told.answer.text}</pre>}
      {told.evidence && <Where evidence={told.evidence} />}
    </section>
  );
}

function AnswerNote({ answer }: { answer: AnswerState }) {
  if (answer.state === "expired") return <p className="text-subtle text-sm">答えの文は、30 日が過ぎたので消しました。</p>;
  if (answer.state === "problem") return <p className="text-sm">答えの文は残せませんでした ({PROBLEMS[answer.problem] ?? answer.problem})。GitHub で確かめてください。</p>;
  return null;
}

export function SessionRuns({ read = readSessionRuns }: { read?: typeof readSessionRuns }) {
  const [params, setParams] = useSearchParams();
  const open = params.get("request");
  const [runs, setRuns] = useState<RunRow[] | null>(null);
  const [error, setError] = useState<string | null>(null);
  const refresh = useCallback(async () => {
    try {
      setRuns((await read<{ runs: RunRow[] }>("")).runs);
      setError(null);
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    }
  }, [read]);
  useEffect(() => { void refresh(); }, [refresh]);
  const show = (id: string | null) => setParams(id ? { request: id } : {}, { replace: true });
  // 一覧は新しい 200 件だけ。 リンクから来た古い仕事も、 答えは読める
  const outside = open !== null && runs !== null && !runs.some((run) => run.requestId === open);

  return (
    <div className="space-y-4 max-w-4xl">
      <header className="flex flex-wrap items-start justify-between gap-2">
        <div className="space-y-1">
          <h1 className="text-lg font-semibold">頼んだ仕事</h1>
          <p className="text-subtle text-sm">クラウドや各環境に頼んだ仕事の、新しい 200 件です。「終わった」は、中身の合格ではありません。</p>
        </div>
        <button type="button" className="px-3 py-1 rounded border border-accent text-accent text-sm" onClick={() => void refresh()}>読み直す</button>
      </header>
      {error && <div role="alert" className="text-danger text-sm">{error}</div>}
      {runs?.length === 0 && <p className="text-subtle text-sm">まだありません。</p>}
      {outside && <article aria-label={open} className="border border-accent rounded p-3"><Answer key={open} id={open} read={read} /></article>}
      {runs?.map((run) => {
        const reading = run.requestId === open;
        return (
          <article key={run.requestId} aria-label={run.requestId} className="border border-border rounded p-3 text-sm space-y-2">
            <div className="flex flex-wrap items-center gap-x-3 gap-y-1">
              <strong className="break-all">{run.workflow.id}</strong>
              <span>{STATES[run.state] ?? run.state}</span>
              {run.answer?.state === "kept" && (
                <button type="button" aria-expanded={reading} className="ml-auto px-3 py-1 rounded border border-accent text-accent" onClick={() => show(reading ? null : run.requestId)}>
                  {reading ? "閉じる" : "答えを読む"}
                </button>
              )}
            </div>
            <div className="text-subtle break-all">
              {run.service} / {run.operation} / {run.target} / 頼んだ {time(run.createdAt)}
              {run.finishedAt && <> / 終わった {time(run.finishedAt)}</>}
              {run.reason && <> / わけ {run.reason}</>}
            </div>
            {run.answer && <AnswerNote answer={run.answer} />}
            {reading && run.answer?.state === "kept" ? <Answer id={run.requestId} read={read} /> : run.evidence && <Where evidence={run.evidence} />}
          </article>
        );
      })}
    </div>
  );
}
