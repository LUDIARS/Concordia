/**
 * 会話 (/chat)。左に相手の一覧 (Cc の AI・動いているセッション)、右に会話。C++ 版の Cc の口を使う。
 * TS 版のセッションの画面 (/sessions/:id・/workplace) とは別の画面。
 *
 * @implements spec/feature/cc-web-screens.md — 会話
 */
import { useNavigate, useParams } from "react-router-dom";
import { useState } from "react";
import { isCancelled, useVisiblePolling } from "../hooks/useVisiblePolling.js";
import { chatApi, type AssistantOverview, type ChatSession } from "./chat/chat-api.js";
import { chatErrorText } from "./chat/chat-text.js";
import { PeerList, sessionChatPath } from "./chat/PeerList.js";
import { SessionConversation } from "./chat/SessionConversation.js";
import { useOpenAssistant } from "./chat/useOpenAssistant.js";

const LIST_INTERVAL_MS = 10_000;

const UNAVAILABLE_TEXT: Record<string, string> = {
  site_offline: "自分の Nexus がつながっていないので、今は使えません。",
};

export function Chat() {
  const { site, run } = useParams<{ site: string; run: string }>();
  const navigate = useNavigate();
  const [assistant, setAssistant] = useState<AssistantOverview | null>(null);
  const [assistantError, setAssistantError] = useState<string | null>(null);
  const [sessions, setSessions] = useState<ChatSession[] | null>(null);
  const [sessionsError, setSessionsError] = useState<string | null>(null);

  useVisiblePolling((signal) => readList(() => chatApi.assistant(signal), signal, setAssistant, setAssistantError));
  const reloadSessions = useVisiblePolling((signal) => readList(async () => (await chatApi.sessions(signal)).items, signal, setSessions, setSessionsError));
  const opening = useOpenAssistant((openedSite, openedRun) => {
    reloadSessions();
    navigate(sessionChatPath(openedSite, openedRun));
  });

  const unavailable = assistantError
    ?? (assistant && !assistant.available ? (assistant.reason && UNAVAILABLE_TEXT[assistant.reason]) || "今は使えません。" : null);
  const activePath = site !== undefined && run !== undefined ? sessionChatPath(site, run) : "";
  return (
    <div className="flex min-h-0 min-w-0 flex-1 overflow-hidden bg-bg">
      <aside className={`${activePath ? "hidden md:block md:w-80" : "w-full md:w-80"} min-h-0 shrink-0 overflow-y-auto overscroll-contain border-r border-border bg-surface/40`}>
        <PeerList assistantProblem={unavailable} sessions={sessions} sessionsProblem={sessionsError} activePath={activePath}
          creating={opening.waiting} canCreate={assistant?.available === true && !assistantError} createError={opening.error} onCreate={opening.open} />
      </aside>
      {site !== undefined && run !== undefined ? (
        <SessionConversation key={activePath} site={site} run={run}
          session={sessions?.find((item) => item.site_id === site && item.run_id === run)} />
      ) : (
        <section className="hidden flex-1 items-center justify-center px-8 md:flex">
          <div className="max-w-sm text-center">
            <h1 className="text-xl font-semibold">会話</h1>
            <p className="mt-3 text-sm text-subtle">左から相手を選びます。Cc の AI には様子を聞いたり作業を頼んだりでき、動いている自分のセッションには文を送れます。</p>
          </div>
        </section>
      )}
    </div>
  );
}

async function readList<T>(read: () => Promise<T>, signal: AbortSignal, save: (value: T) => void, fail: (error: string | null) => void): Promise<number | null> {
  try {
    const value = await read();
    if (isCancelled(signal)) return null;
    save(value);
    fail(null);
  } catch (cause) {
    if (isCancelled(signal)) return null;
    fail(chatErrorText(cause));
  }
  return LIST_INTERVAL_MS;
}
