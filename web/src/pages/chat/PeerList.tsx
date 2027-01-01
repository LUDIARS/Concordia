import type { ReactNode } from "react";
import { Link } from "react-router-dom";
import type { ChatSession } from "./chat-api.js";
import { assistantTitle, stateText } from "./chat-text.js";

export const sessionChatPath = (site: string, run: string) => `/chat/session/${encodeURIComponent(site)}/${encodeURIComponent(run)}`;

function Peer({ to, active, title, note, live }: { to: string; active: boolean; title: string; note: string; live: boolean }) {
  return (
    <li>
      <Link to={to} aria-current={active ? "page" : undefined}
        className={`block rounded-lg border px-3 py-2 text-sm ${active ? "border-accent/40 bg-accent/15 text-text" : "border-transparent text-text hover:bg-muted"}`}>
        <div className="flex gap-2"><span aria-hidden="true" className={live ? "text-ok" : "text-subtle"}>●</span><span className="truncate">{title}</span></div>
        <div className="truncate pl-4 text-xs text-subtle">{note}</div>
      </Link>
    </li>
  );
}

function Group({ title, problem, empty, count, children, action }: {
  title: string; problem: string | null; empty: string; count: number | null; children: ReactNode; action?: ReactNode;
}) {
  return (
    <section aria-label={title} className="space-y-1">
      <div className="flex items-center justify-between px-1"><h2 className="text-sm font-semibold">{title}</h2>{action}</div>
      {problem && <p role="status" className="px-1 text-xs text-warn">{problem}</p>}
      {!problem && count === null && <p role="status" className="px-1 text-xs text-subtle">読み込み中…</p>}
      {!problem && count === 0 && <p className="px-1 text-xs text-subtle">{empty}</p>}
      <ul className="space-y-0.5">{children}</ul>
    </section>
  );
}

function SessionPeer({ session, activePath, kind }: { session: ChatSession; activePath: string; kind: string | null }) {
  const to = sessionChatPath(session.site_id, session.run_id);
  const note = [kind, session.project, session.provider, session.connected ? stateText(session.state) : "Nexus とつながっていません"].filter(Boolean).join(" · ");
  return <Peer to={to} active={to === activePath} title={session.title || (kind ? assistantTitle(session.opened_at) : session.project || session.run_id)} note={note}
    live={session.connected && (session.state === "active" || session.state === "open")} />;
}

/** 会話の相手の一覧 (Cc の AI との会話と、動いているセッション)。 */
export function PeerList({ assistantProblem, sessions, sessionsProblem, activePath, creating, canCreate, createError, onCreate }: {
  assistantProblem: string | null;
  sessions: ChatSession[] | null; sessionsProblem: string | null;
  activePath: string; creating: boolean; canCreate: boolean; createError: string | null; onCreate: () => void;
}) {
  const assistants = sessions?.filter((session) => session.assistant) ?? null;
  const others = sessions?.filter((session) => !session.assistant) ?? null;
  return (
    <nav aria-label="会話の相手" className="space-y-5 p-3">
      <Group title="Cc の AI" problem={assistantProblem} empty="開いている会話はありません。" count={assistants?.length ?? null}
        action={<button type="button" disabled={!canCreate || creating} onClick={onCreate}
          className="rounded border border-border px-2 py-1 text-xs text-accent hover:bg-muted disabled:opacity-50">{creating ? "開いています…" : "新しい会話"}</button>}>
        {assistants?.map((session) => <SessionPeer key={sessionChatPath(session.site_id, session.run_id)} session={session} activePath={activePath} kind="Cc の AI" />)}
      </Group>
      {createError && <p role="alert" className="px-1 text-xs text-danger">{createError}</p>}
      <Group title="動いているセッション" problem={sessionsProblem} empty="動いている自分のセッションはありません。" count={others?.length ?? null}>
        {others?.map((session) => <SessionPeer key={sessionChatPath(session.site_id, session.run_id)} session={session} activePath={activePath} kind={null} />)}
      </Group>
    </nav>
  );
}
