/**
 * 作業の一覧 (/work-items)。各自の Nexus が報告した作業を「自分だけ」と「組織全体」で見る。
 * 組織全体は、プロジェクトごとの件数と状態だけ (人の名前と題は、届いても出さない)。
 *
 * @implements spec/feature/cc-web-screens.md — 作業の一覧
 */
import { useState } from "react";
import { Link } from "react-router-dom";
import { ReconnectingStatus } from "../components/ReconnectingStatus.js";
import { ccRequest, explainError } from "../lib/cc-request.js";
import { WORK_STATES, WORK_STATE_LABEL, WORK_STATE_STYLE, type WorkState } from "../lib/work-state.js";
import { sessionChatPath } from "./chat/PeerList.js";
import { usePolling } from "./control/usePolling.js";

const REFRESH_MS = 30_000;
const WORK_URL = "/v1/nexus/work";
const ERRORS: Record<string, string> = { nexus_work_unavailable: "この Cc では、作業の一覧を使えません。" };

interface OwnWork {
  siteId: string; workId: string; runId: string | null; projectKey: string | null; title: string;
  state: WorkState; startedAt: string | null; updatedAt: string;
}
interface OrgProject { projectKey: string | null; total: number; states: Partial<Record<WorkState, number>> }

async function load<T>(scope: "mine" | "org", signal: AbortSignal): Promise<T> {
  try {
    return await ccRequest<T>(`${WORK_URL}?scope=${scope}`, { signal });
  } catch (error) {
    if (signal.aborted) throw error;
    throw error instanceof TypeError ? error : new Error(explainError(error, ERRORS));
  }
}

function StateBadge({ state }: { state: WorkState }) {
  return <span className={`whitespace-nowrap rounded px-1.5 py-0.5 text-xs ${WORK_STATE_STYLE[state] ?? WORK_STATE_STYLE.unknown}`}>{WORK_STATE_LABEL[state] ?? WORK_STATE_LABEL.unknown}</span>;
}

function LoadState({ data, error, reconnecting }: { data: unknown; error: string | null; reconnecting: boolean }) {
  if (reconnecting) return <ReconnectingStatus />;
  if (error) return <p role="alert" className="text-sm text-warn">{error}</p>;
  return data ? null : <p role="status" className="text-sm text-subtle">読み込み中…</p>;
}

function OwnWorkList() {
  const work = usePolling((signal) => load<{ items: OwnWork[] }>("mine", signal), REFRESH_MS);
  const items = work.data?.items ?? [];
  return <>
    <LoadState {...work} />
    {work.data && items.length === 0 && (
      <p className="text-sm text-subtle">自分の作業はありません。サインインしていない画面や、自分の Nexus がまだ報告していないときも空になります。</p>
    )}
    <ul className="space-y-2">
      {items.map((item) => (
        <li key={`${item.siteId}/${item.workId}`} className="flex flex-wrap items-center gap-x-3 gap-y-1 rounded border border-border bg-surface px-3 py-2 text-sm">
          <StateBadge state={item.state} />
          <span className="min-w-0 flex-1 break-words">{item.title}</span>
          <span className="text-xs text-subtle">{item.projectKey ?? "プロジェクトなし"} · {new Date(item.updatedAt).toLocaleString("ja-JP")}</span>
          {item.runId && item.state !== "done" && item.state !== "stopped" && (
            <Link to={sessionChatPath(item.siteId, item.runId)} className="text-xs text-accent underline">会話</Link>
          )}
        </li>
      ))}
    </ul>
  </>;
}

function OrgWorkTable() {
  const work = usePolling((signal) => load<{ projects: OrgProject[] }>("org", signal), REFRESH_MS);
  const projects = work.data?.projects ?? [];
  return <>
    <LoadState {...work} />
    {work.data && projects.length === 0 && <p className="text-sm text-subtle">報告された作業はまだありません。</p>}
    {projects.length > 0 && (
      <div className="overflow-x-auto rounded border border-border">
        <table className="w-full text-sm">
          <thead className="bg-muted text-left text-xs text-subtle">
            <tr><th className="px-3 py-2">プロジェクト</th><th className="px-3 py-2 text-right">全部</th>
              {WORK_STATES.map((state) => <th key={state} className="whitespace-nowrap px-3 py-2 text-right">{WORK_STATE_LABEL[state]}</th>)}</tr>
          </thead>
          <tbody>
            {projects.map((project) => (
              <tr key={project.projectKey ?? ""} className="border-t border-border">
                <th scope="row" className="px-3 py-2 text-left font-medium">{project.projectKey ?? "プロジェクトなし"}</th>
                <td className="px-3 py-2 text-right">{project.total}</td>
                {WORK_STATES.map((state) => {
                  const count = project.states[state] ?? 0;
                  return <td key={state} className={`px-3 py-2 text-right ${count === 0 ? "text-subtle" : ""}`}>{count}</td>;
                })}
              </tr>
            ))}
          </tbody>
        </table>
      </div>
    )}
  </>;
}

export function WorkItems() {
  const [scope, setScope] = useState<"mine" | "org">("mine");
  return (
    <div className="max-w-5xl space-y-4">
      <header className="flex flex-wrap items-center gap-3">
        <h1 className="text-xl font-semibold">作業の一覧</h1>
        <div role="group" aria-label="見る範囲" className="flex overflow-hidden rounded border border-border text-sm">
          {([["mine", "自分だけ"], ["org", "組織全体"]] as const).map(([value, label]) => (
            <button key={value} type="button" aria-pressed={scope === value} onClick={() => setScope(value)}
              className={`px-3 py-1 ${scope === value ? "bg-accent/15 text-accent" : "text-subtle hover:bg-muted"}`}>{label}</button>
          ))}
        </div>
      </header>
      <p className="text-xs text-subtle">
        {scope === "mine" ? "自分の Nexus が報告した作業です。ほかの人には題を見せません。" : "プロジェクトごとの件数と状態だけです。だれの作業か・何の作業かは出しません。"}
      </p>
      {scope === "mine" ? <OwnWorkList /> : <OrgWorkTable />}
    </div>
  );
}
