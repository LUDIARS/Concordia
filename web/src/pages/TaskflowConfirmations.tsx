import { useEffect, useState, type FormEvent } from "react";
import { useSearchParams } from "react-router-dom";
import { api, type ConfirmationItem, type ConfirmationSelection, type ConfirmationSheet } from "../api.js";

const outcomeLabel = {
  queued: "受付済み",
  done: "確認済み",
  problem: "問題あり・メモ記録済み",
  changed: "対象変更済み",
  unknown: "結果不明",
};
const dateFormat = new Intl.DateTimeFormat("ja-JP", { timeZone: "Asia/Tokyo", dateStyle: "short", timeStyle: "short" });
const control = "rounded border border-border px-2 py-1 disabled:opacity-50";

function PullRequest({ reference }: { reference: string }) {
  return /^https:\/\/github\.com\/[\w.-]+\/[\w.-]+\/pull\/\d+$/u.test(reference)
    ? <a href={reference} target="_blank" rel="noreferrer" className="text-accent underline break-all">{reference}</a>
    : <span className="break-all">{reference}</span>;
}

function ProjectPage({ sheet, project, refresh }: { sheet: ConfirmationSheet; project: number; refresh(): void }) {
  const [page, setPage] = useState(0);
  const [items, setItems] = useState<ConfirmationItem[] | null>(null);
  const [draft, setDraft] = useState<Record<string, ConfirmationSelection>>({});
  const [saving, setSaving] = useState(false);
  const [message, setMessage] = useState("");
  const [error, setError] = useState("");
  const [reload, setReload] = useState(0);
  const date = sheet.date;
  const selected = Object.values(draft);
  const total = sheet.projects.find(item => item.id === project)?.total ?? 0;
  const pages = Math.ceil(total / sheet.pageSize);

  useEffect(() => {
    let current = true;
    void api.confirmationPage(date, project, page).then(result => {
      if (!current) return;
      setItems(result.items);
      setError("");
      setDraft(previous => Object.fromEntries(Object.entries(previous).filter(([id]) =>
        result.items.some(item => item.taskId === id && !item.outcome))));
    }).catch(() => { if (current) setError("確認項目を取得できませんでした。"); });
    return () => { current = false; };
  }, [date, project, page, reload, sheet]);

  function choose(item: ConfirmationItem, action: ConfirmationSelection["action"] | "") {
    setDraft(previous => {
      const next = { ...previous };
      if (!action) delete next[item.taskId];
      else next[item.taskId] = { taskId: item.taskId, revision: item.revision, action,
        note: action === "problem" ? next[item.taskId]?.note ?? "" : "" };
      return next;
    });
  }

  async function submit(event: FormEvent<HTMLFormElement>) {
    event.preventDefault();
    if (saving || !selected.length) return;
    setSaving(true);
    setMessage("");
    setError("");
    try {
      const result = await api.submitConfirmations(date, project, selected);
      setDraft({});
      setMessage(`${result.accepted} 件を受け付けました。${result.skipped ? `受付済みまたは変更済み ${result.skipped} 件。` : ""}`);
    } catch {
      setDraft({});
      setMessage("送信結果を確認できませんでした。一覧を更新して受付状態を確認してください。");
    } finally {
      setSaving(false);
      setReload(value => value + 1);
      refresh();
    }
  }

  function move(next: number) {
    setItems(null);
    setMessage("");
    setPage(next);
  }

  return <section className="space-y-3">
    {error && <p role="alert">{error}</p>}
    {message && <p role="status">{message}</p>}
    {items === null && !error && <p role="status">確認項目を取得中…</p>}
    {items?.length === 0 && <p>確認項目はありません。</p>}
    {!!items?.length && <form onSubmit={event => void submit(event)} className="space-y-3">
      {items.map(item => <article key={item.taskId} className="border border-border rounded p-3 space-y-2">
        <h2 className="font-medium">{item.title}</h2>
        <p className="text-xs text-subtle">actio:{item.taskId}</p>
        <ul className="text-sm">
          {item.prs.map(reference => <li key={reference}><PullRequest reference={reference} /></li>)}
          {!item.prs.length && <li>対応 PR の参照なし</li>}
        </ul>
        {item.outcome ? <div className="text-sm">
          <strong>{outcomeLabel[item.outcome]}</strong>
          {item.actor && <span> · {item.actor === "local-admin" ? "ローカル管理者" : item.actor}</span>}
          {item.at !== null && <span> · {dateFormat.format(item.at)} JST</span>}
          {item.note && <p className="whitespace-pre-wrap">{item.note}</p>}
          {item.outcome === "unknown" && <p className="text-subtle">Actio の本文と状態を確認してください。操作 ID {item.decisionId}</p>}
        </div> : <div className="space-y-2">
          <label className="flex gap-2 items-center">
            <span>確認結果</span>
            <select className={control} aria-label={`${item.title} の確認結果`} disabled={saving}
              value={draft[item.taskId]?.action ?? ""} onChange={event => {
                const action = event.currentTarget.value;
                if (action === "" || action === "confirmed" || action === "problem") choose(item, action);
              }}>
              <option value="">未チェック</option>
              <option value="confirmed">確認した</option>
              <option value="problem">問題あり</option>
            </select>
          </label>
          {draft[item.taskId]?.action === "problem" && <label className="block space-y-1">
            <span>問題のメモ</span>
            <textarea className={`${control} block w-full`} required maxLength={1000} disabled={saving}
              value={draft[item.taskId]?.note ?? ""} onChange={event => {
                const note = event.currentTarget.value;
                setDraft(previous => ({ ...previous, [item.taskId]: { taskId: item.taskId, revision: item.revision, action: "problem", note } }));
              }} />
          </label>}
        </div>}
      </article>)}
      <div className="flex flex-wrap gap-2">
        <button className={control} type="submit" disabled={saving || !selected.length || selected.some(item => item.action === "problem" && !item.note.trim())}>
          {saving ? "送信中…" : `${selected.length} 件の確認結果を送信`}
        </button>
        {!!selected.length && <button className={control} type="button" disabled={saving} onClick={() => setDraft({})}>選択を取り消す</button>}
      </div>
    </form>}
    {pages > 1 && <div className="flex items-center gap-3">
      <button className={control} disabled={saving || !!selected.length || page === 0} onClick={() => move(page - 1)}>前へ</button>
      <span>{page + 1} / {pages} ページ</span>
      <button className={control} disabled={saving || !!selected.length || page + 1 >= pages} onClick={() => move(page + 1)}>次へ</button>
    </div>}
  </section>;
}

export function TaskflowConfirmations() {
  const [query] = useSearchParams();
  const date = query.get("date") ?? "";
  const [sheet, setSheet] = useState<ConfirmationSheet | null>();
  const [project, setProject] = useState(0);
  const [error, setError] = useState(false);
  const [reload, setReload] = useState(0);
  const refresh = () => setReload(value => value + 1);

  useEffect(() => {
    let current = true;
    void api.confirmationSheet(date).then(result => {
      if (!current) return;
      setSheet(result.sheet);
      setError(false);
      setProject(previous => {
        const projects = result.sheet?.projects ?? [];
        return projects.some(item => item.id === previous && !item.error)
          ? previous : projects.find(item => item.total > 0 && !item.error)?.id ?? 0;
      });
    }).catch(() => { if (current) setError(true); });
    return () => { current = false; };
  }, [date, reload]);

  useEffect(() => {
    if (sheet?.status !== "scanning" && !sheet?.projects.some(item => item.queued > 0)) return;
    const timer = setTimeout(() => setReload(value => value + 1), 5000);
    return () => clearTimeout(timer);
  }, [sheet, reload]);

  return <div className="max-w-4xl space-y-4">
    <header className="flex items-center justify-between gap-3">
      <h1 className="text-xl font-semibold">確認チェックシート</h1>
      <button className={control} onClick={refresh}>更新</button>
    </header>
    {error && <p role="alert">確認チェックシートを取得できませんでした。Cc の管理者として開いてください。</p>}
    {!error && sheet === undefined && <p role="status">棚卸しを取得中…</p>}
    {!error && sheet === null && <p>棚卸しの記録がありません。</p>}
    {sheet && <>
      <p>{sheet.date} (JST)</p>
      {sheet.status === "scanning" && <p role="status">棚卸し中です。</p>}
      {sheet.status === "interrupted" && <p role="alert">棚卸し結果を確認できませんでした。</p>}
      {sheet.discoveryFailed && <p role="alert">プロジェクト一覧を取得できず、対象件数は不明です。</p>}
      {sheet.status === "ready" && !sheet.discoveryFailed && <>
        <p className="text-sm">
          確認対象 {sheet.projects.reduce((sum, item) => sum + item.total, 0)} 件 /
          取得不可 {sheet.projects.filter(item => item.error).length} 件 /
          受付済み {sheet.projects.reduce((sum, item) => sum + item.queued, 0)} 件 /
          結果不明 {sheet.projects.reduce((sum, item) => sum + item.unknown, 0)} 件
        </p>
        {sheet.projects.some(item => item.error) && <ul className="text-sm">
          {sheet.projects.filter(item => item.error).map(item =>
            <li key={item.id}>{item.name} · {item.error === "timeout" ? "取得時間切れ" : "取得不可"}</li>)}
        </ul>}
        {sheet.projects.some(item => item.total > 0) && <label className="flex items-center gap-2">
          <span>プロジェクト</span>
          <select className={control} value={project} onChange={event => setProject(Number(event.currentTarget.value))}>
            {sheet.projects.filter(item => item.total > 0 && !item.error).map(item =>
              <option key={item.id} value={item.id}>{item.name} ({item.total} 件)</option>)}
          </select>
        </label>}
        {project > 0 && <ProjectPage key={`${sheet.date}:${project}`} sheet={sheet} project={project} refresh={refresh} />}
      </>}
    </>}
  </div>;
}
