/**
 * 会話 (/chat)。左に相手の一覧 (Cc の AI・動いているセッション)、右に会話。C++ 版の Cc の口を使う。
 * TS 版のセッションの画面 (/sessions/:id・/workplace) とは別の画面。
 *
 * @implements spec/feature/cc-web-screens.md — 会話
 */
import { useRef, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";
import { isCancelled, useVisiblePolling } from "../hooks/useVisiblePolling.js";
import { isDeliveryUncertain } from "../lib/cc-request.js";
import { AssistantConversation } from "./chat/AssistantConversation.js";
import { chatApi, type AssistantOverview, type ChatSession } from "./chat/chat-api.js";
import { chatErrorText } from "./chat/chat-text.js";
import { PeerList, sessionChatPath, threadPath } from "./chat/PeerList.js";
import { SessionConversation } from "./chat/SessionConversation.js";

const LIST_INTERVAL_MS = 10_000;

/** 理由は、文で来ることも決まった語 (native/src/ai) で来ることもある。 */
const UNAVAILABLE_TEXT: Record<string, string> = {
  disabled: "Cc の AI は、この Cc では使えません (設定で切ってあります)。",
  no_key: "組織の API キーがまだ設定されていません。",
  stopped: "Cc の AI は、停止スイッチで止めてあります。",
  required_limit_missing: "Cc の AI の費用の上限がまだ決まっていないので、使えません。",
  budget_unavailable: "費用の記録を使えないので、今は使えません。",
};

export function Chat() {
  const { threadId, site, run } = useParams<{ threadId: string; site: string; run: string }>();
  const navigate = useNavigate();
  const [assistant, setAssistant] = useState<AssistantOverview | null>(null);
  const [assistantError, setAssistantError] = useState<string | null>(null);
  const [sessions, setSessions] = useState<ChatSession[] | null>(null);
  const [sessionsError, setSessionsError] = useState<string | null>(null);
  const [creating, setCreating] = useState(false);
  const [createError, setCreateError] = useState<string | null>(null);
  const createLock = useRef(false);

  const reloadThreads = useVisiblePolling((signal) => readList(() => chatApi.assistant(signal), signal, setAssistant, setAssistantError));
  useVisiblePolling((signal) => readList(async () => (await chatApi.sessions(signal)).items, signal, setSessions, setSessionsError));

  const create = async () => {
    if (createLock.current) return;
    createLock.current = true;
    setCreating(true);
    setCreateError(null);
    try {
      const { thread } = await chatApi.createThread();
      navigate(threadPath(thread.id));
    } catch (cause) {
      setCreateError(isDeliveryUncertain(cause) ? "会話を作れたか分かりません。一覧を確かめてください。" : chatErrorText(cause));
    } finally {
      createLock.current = false;
      setCreating(false);
      reloadThreads();
    }
  };

  const unavailable = assistantError
    ?? (assistant && !assistant.available ? (assistant.reason && UNAVAILABLE_TEXT[assistant.reason]) || assistant.reason || "今は使えません。" : null);
  const session = site !== undefined && run !== undefined ? { site, run } : null;
  const activePath = threadId !== undefined ? threadPath(threadId) : session ? sessionChatPath(session.site, session.run) : "";
  return (
    <div className="flex min-h-0 min-w-0 flex-1 overflow-hidden bg-bg">
      <aside className={`${activePath ? "hidden md:block md:w-80" : "w-full md:w-80"} min-h-0 shrink-0 overflow-y-auto overscroll-contain border-r border-border bg-surface/40`}>
        <PeerList threads={assistant?.threads ?? null} threadsProblem={unavailable} sessions={sessions} sessionsProblem={sessionsError}
          activePath={activePath} creating={creating} canCreate={assistant?.available === true && !assistantError} createError={createError} onCreate={() => void create()} />
      </aside>
      {threadId !== undefined ? (
        <AssistantConversation key={activePath} threadId={threadId} unavailable={unavailable} onRemoved={() => { reloadThreads(); navigate("/chat"); }} />
      ) : session ? (
        <SessionConversation key={activePath} site={session.site} run={session.run}
          session={sessions?.find((item) => item.site_id === session.site && item.run_id === session.run)} />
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
