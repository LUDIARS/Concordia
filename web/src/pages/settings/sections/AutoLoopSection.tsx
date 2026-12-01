import { useEffect, useState } from "react";
import { api } from "../../../api.js";

type Projects = Awaited<ReturnType<typeof api.autoLoopProjects>>["projects"];

export function AutoLoopSection() {
  const [projects, setProjects] = useState<Projects | null>(null);
  const [pending, setPending] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  useEffect(() => {
    let cancelled = false;
    void api.autoLoopProjects().then(({ projects }) => {
      if (!cancelled) setProjects(projects);
    }).catch(() => {
      if (!cancelled) setError("プロジェクト設定を取得できませんでした。");
    });
    return () => { cancelled = true; };
  }, []);

  async function update(code: string, enabled: boolean) {
    setPending(code);
    setError(null);
    try {
      const result = await api.setAutoLoopProject(code, enabled);
      setProjects((rows) => rows?.map((row) => row.code === code ? { ...row, enabled: result.enabled } : row) ?? null);
    } catch {
      setError(`[${code}] の設定を保存できませんでした。`);
    } finally {
      setPending(null);
    }
  }

  return (
    <div className="space-y-3">
      <h2 className="text-base font-semibold">オートループ</h2>
      <p className="text-sm text-muted-foreground">有効にしたプロジェクトの未着手 Actio タスクを点検し、順番に委託します。</p>
      {error && <p role="alert" className="text-sm text-destructive">{error}</p>}
      {projects === null && !error && <p role="status" className="text-sm">読み込み中</p>}
      {projects?.length === 0 && <p className="text-sm">登録済みのプロジェクトがありません。</p>}
      {projects?.map(({ code, project, enabled }) => (
        <label key={code} className="flex items-center justify-between gap-3 border-t border-border py-2 text-sm">
          <span>[{code}] {project}</span>
          <input type="checkbox" checked={enabled} disabled={pending !== null}
            onChange={(event) => void update(code, event.currentTarget.checked)} />
        </label>
      ))}
    </div>
  );
}
