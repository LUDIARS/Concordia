import { useEffect, useState } from "react";
import { api, type AutoLoopCounts, type AutoLoopStatus } from "../../../api.js";
import { AutoLoopEffectiveState } from "./AutoLoopEffectiveState.js";
import { AutoLoopSites } from "./AutoLoopSites.js";

const COUNTS = {
  waiting: "待ち",
  processing: "処理中",
  humanReply: "人の返事待ち",
  implementedReview: "実装済み判定の確認待ち",
  failed: "失敗",
  timedOut: "停滞による打ち切り",
} satisfies Record<keyof AutoLoopCounts, string>;

function Counts({ counts }: { counts: AutoLoopCounts }) {
  return <dl className="flex flex-wrap gap-x-4 gap-y-1 text-xs text-muted-foreground">
    {(Object.keys(COUNTS) as Array<keyof AutoLoopCounts>).map(key => (
      <div key={key} className="flex items-baseline gap-1.5">
        <dt>{COUNTS[key]}</dt><dd className="tabular-nums font-medium text-foreground">{counts[key] ?? 0}</dd>
      </div>
    ))}
  </dl>;
}

interface ScopeRow {
  id: string;
  name: string;
  enabled: boolean;
  available?: boolean;
  counts: AutoLoopCounts;
}

function ScopeList({ title, emptyMessage, rows, disabled, update }: {
  title: string;
  emptyMessage: string;
  rows: ScopeRow[];
  disabled: boolean;
  update(id: string, enabled: boolean): void;
}) {
  return <fieldset className="space-y-2">
    <legend className="text-sm font-medium">{title}</legend>
    {rows.length === 0 && <p className="text-sm text-muted-foreground">{emptyMessage}</p>}
    {rows.map(({ id, name, enabled, available, counts }) => (
      <div key={id} className="space-y-1.5 border-t border-border py-2">
        <label className="flex items-center justify-between gap-3 text-sm">
          <span>{name}</span>
          <input type="checkbox" checked={enabled} disabled={disabled || (!enabled && available === false)}
            onChange={event => update(id, event.currentTarget.checked)} />
        </label>
        <Counts counts={counts} />
      </div>
    ))}
  </fieldset>;
}

export function AutoLoopSection() {
  const [status, setStatus] = useState<AutoLoopStatus | null>(null);
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [readError, setReadError] = useState(false);

  useEffect(() => {
    if (saving) return;
    let stopped = false;
    let timer: ReturnType<typeof setTimeout>;
    async function refresh() {
      let delay = 15_000;
      try {
        const next = await api.autoLoopStatus();
        if (stopped) return;
        setStatus(next);
        setReadError(false);
        if (next.tasksState === "loading" || next.categoriesState === "loading") delay = 1_000;
      } catch {
        if (stopped) return;
        setReadError(true);
      } finally {
        if (!stopped) timer = setTimeout(() => void refresh(), delay);
      }
    }
    void refresh();
    return () => { stopped = true; clearTimeout(timer); };
  }, [saving]);

  async function update(kind: "projects" | "categories", id: string, enabled: boolean) {
    setSaving(true);
    setError(null);
    try {
      const result = await (kind === "projects" ? api.setAutoLoopProject(id, enabled) : api.setAutoLoopCategory(id, enabled));
      setStatus(current => current && (kind === "projects"
        ? { ...current, projects: current.projects.map(row => row.code === id ? { ...row, enabled: result.enabled } : row) }
        : { ...current, categories: current.categories.map(row => row.label === id ? { ...row, enabled: result.enabled } : row) }));
    } catch {
      setError(`「${id}」の設定を保存できませんでした。`);
    } finally {
      setSaving(false);
    }
  }

  async function updateStampede(enabled: boolean) {
    setSaving(true);
    setError(null);
    try {
      const result = await api.setAutoLoopStampede(enabled);
      setStatus(current => current && { ...current, stampede: result.stampede });
    } catch {
      setError("スタンピードモードを保存できませんでした。");
    } finally {
      setSaving(false);
    }
  }

  // C++ 版は、 スイッチを各自の Nexus が持つ。 届いた値を見せるだけにする
  const readOnly = status?.managedBy === "nexus";
  const locked = saving || readError || readOnly;

  return (
    <div className="space-y-4">
      <h2 className="text-base font-semibold">オートループ</h2>
      <p className="text-sm text-muted-foreground">{readOnly
        ? "作業を選んで進めるのは各自の Nexus です。スイッチは Nexus の設定ファイルで変えます。ここは届いた状況を見るだけです。"
        : "プロジェクトかカテゴリのどちらかが ON の未着手タスクを点検し、順番に委託します。"}</p>
      {error && <p role="alert" className="text-sm text-destructive">{error}</p>}
      {readError && <p role="status" className="text-sm">状況を更新できませんでした。</p>}
      {!status && !readError && <p role="status" className="text-sm">読み込み中</p>}
      {status && <>
        <AutoLoopEffectiveState effective={status.effective} readOnly={readOnly} />
        {readOnly && <AutoLoopSites sites={status.sites ?? []} claims={status.claims ?? []} />}
        <div className="space-y-1.5 rounded-md border border-border p-3">
          <h3 className="text-sm font-medium">全体</h3>
          <label className="flex items-center justify-between gap-3 text-sm">
            <span>スタンピードモード</span>
            <input type="checkbox" checked={status.stampede} disabled={locked}
              onChange={event => void updateStampede(event.currentTarget.checked)} />
          </label>
          <p className="text-xs text-muted-foreground">ON の間は Actio 連携済みの全プロジェクトの未着手タスクを、新しい順に 5 件まで同時に委託します。</p>
          <Counts counts={status.totals} />
          <p className="text-sm">同時処理 {status.slots.used} / {status.slots.limit} 件</p>
          <p className="text-sm">今日の日報 {status.reportTime} JST</p>
          {status.tasksState === "loading" && <p role="status" className="text-sm">Actio の件数を取得中です。</p>}
          {status.tasksState === "stale" && <p role="status" className="text-sm">{readOnly ? "件数の届いていない Nexus があります。" : "Actio の件数を更新できませんでした。"}</p>}
        </div>
        <ScopeList title="プロジェクト" emptyMessage="登録済みのプロジェクトがありません。"
          rows={status.projects.map(row => ({ ...row, id: row.code, name: `[${row.code}] ${row.project}` }))}
          disabled={locked} update={(id, enabled) => void update("projects", id, enabled)} />
        <ScopeList title="Actio カテゴリ" emptyMessage={status.categoriesState === "ready" ? "カテゴリがありません。" : ""}
          rows={status.categories.map(row => ({ ...row, id: row.label, name: row.label }))}
          disabled={locked} update={(id, enabled) => void update("categories", id, enabled)} />
        {status.categoriesState === "loading" && <p role="status" className="text-sm">Actio のカテゴリを取得中です。</p>}
        {status.categoriesState === "stale" && !readOnly && <p role="status" className="text-sm">Actio のカテゴリを更新できませんでした。</p>}
      </>}
    </div>
  );
}
