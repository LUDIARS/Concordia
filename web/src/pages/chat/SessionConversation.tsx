import { useMemo, useRef, useState } from "react";
import { isCancelled, useVisiblePolling } from "../../hooks/useVisiblePolling.js";
import { CcError } from "../../lib/cc-request.js";
import { ChatInput } from "../session-chat/ChatInput.js";
import { MessageItem } from "../session-chat/MessageItem.js";
import { chatApi, type ChatSession, type LiveMessage, type PromptAnswer, type SessionPage } from "./chat-api.js";
import { applyPage, liveToMessage } from "./chat-messages.js";
import { chatErrorText, closedText, rejectedText, stateText } from "./chat-text.js";
import { ConversationHeader } from "./ConversationHeader.js";
import { ConversationLog } from "./ConversationLog.js";
import { PromptCard } from "./PromptCard.js";
import { useSessionRequests, type TrackedRequest } from "./useSessionRequests.js";

const LIVE_INTERVAL_MS = 1_500;
const RETRY_MS = 5_000;
const UNSUPPORTED_RETRY_MS = 10_000;
const MAX_TEXT = 8_000;

type View = Pick<SessionPage, "status" | "closed_reason" | "state" | "truncated">;
const notUsed = async () => undefined;

/**
 * 動いているセッションとの会話 (Cc の AI との会話も、Nexus が開いたセッションの 1 つ)。本文はこの部品の中 (メモリ) にだけ置く。
 * 読むのをやめると Cc が Nexus へ「もう見ていない」と伝えるので、隠れた画面では読まない。
 *
 * @implements spec/feature/cc-web-screens.md — 動いているセッションとの会話
 */
export function SessionConversation({ site, run, session }: { site: string; run: string; session: ChatSession | undefined }) {
  const [messages, setMessages] = useState<LiveMessage[]>([]);
  const [view, setView] = useState<View | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [controlError, setControlError] = useState<string | null>(null);
  const cursor = useRef<string | null>(null);
  const requests = useSessionRequests();

  const reload = useVisiblePolling(async (signal) => {
    try {
      const page = await chatApi.session(site, run, cursor.current, signal);
      if (isCancelled(signal)) return null;
      cursor.current = page.cursor;
      setMessages((current) => applyPage(current, page));
      setView({ status: page.status, closed_reason: page.closed_reason, state: page.state, truncated: page.truncated });
      setError(null);
      if (page.status === "closed") return null;
      return page.status === "unsupported" ? UNSUPPORTED_RETRY_MS : LIVE_INTERVAL_MS;
    } catch (cause) {
      if (isCancelled(signal)) return null;
      setError(chatErrorText(cause));
      return cause instanceof CcError && cause.status < 500 && cause.status !== 429 ? null : RETRY_MS;
    }
  });

  const open = view?.status === "live" && error === null;
  const shown = useMemo(() => messages.map((message) => ({ message, view: message.prompt ? null : liveToMessage(message) })), [messages]);

  const submit = async (text: string): Promise<string | null> => {
    if ([...text].length > MAX_TEXT) return `${MAX_TEXT} 文字までにしてください。`;
    return requests.send({ kind: "message", text, post: (id) => chatApi.sendToSession(site, run, id, text) });
  };
  const reply = (promptId: string) => (answer: PromptAnswer, label: string) =>
    requests.send({ kind: "reply", text: label, promptId, post: (id) => chatApi.replyToSession(site, run, id, promptId, answer) });
  const control = async (action: "interrupt" | "end") => {
    if (action === "end" && !window.confirm("このセッションを終えますか？ 途中の作業は止まります。")) return;
    setControlError(await requests.send({ kind: action, text: "", post: (id) => chatApi.controlSession(site, run, id, action) }));
  };
  const waitingFor = (kind: TrackedRequest["kind"]) => requests.items.some((item) => item.kind === kind && item.result === "pending");

  const assistant = session?.assistant === true;
  return (
    <section aria-label={assistant ? "Cc の AI との会話" : "セッションとの会話"} className="flex min-h-0 min-w-0 flex-1 flex-col overflow-hidden">
      <ConversationHeader title={session?.title || (assistant ? "Cc の AI" : session?.project || run)}
        note={[assistant ? "頼んだ作業は、人がカードで承認するまで始まりません" : null, session?.project, session?.provider, stateText(view?.state ?? session?.state)].filter(Boolean).join(" · ")}>
        <button type="button" disabled={!open || waitingFor("interrupt")} onClick={() => void control("interrupt")}
          className="rounded border border-border px-2 py-1 text-xs hover:bg-muted disabled:opacity-50">止める</button>
        <button type="button" disabled={!open || waitingFor("end")} onClick={() => void control("end")}
          className="rounded border border-danger/60 px-2 py-1 text-xs text-danger disabled:opacity-50">終える</button>
      </ConversationHeader>
      <ConversationLog version={messages}>
        {view?.truncated && <p className="text-center text-xs text-subtle">これより前の文は、Nexus の画面で見られます。</p>}
        {assistant && open && shown.length === 0 && <p className="text-sm text-subtle">今の作業・カード・使用量の様子を聞いたり、作業を頼んだりできます。</p>}
        {shown.map(({ message, view: plain }) => plain
          ? <MessageItem key={message.id} message={plain} onAnswer={notUsed} onPermission={notUsed} />
          : <PromptCard key={message.id} message={message} disabled={!open} onReply={reply(message.prompt!.id)}
              sent={requests.items.find((item) => item.promptId === message.prompt!.id)} />)}
      </ConversationLog>
      <SessionStatus view={view} error={error} onReload={reload} />
      <SentList items={requests.items} onDismiss={requests.dismiss} />
      {controlError && <p role="alert" className="px-4 py-1 text-xs text-danger">{controlError}</p>}
      <ChatInput onSubmit={submit} disabled={!open} emojiPicker={false} placeholder={assistant ? "Cc の AI に聞く・頼む" : "このセッションへ送る文"} />
    </section>
  );
}

function SessionStatus({ view, error, onReload }: { view: View | null; error: string | null; onReload: () => void }) {
  const closed = view?.status === "closed";
  const text = error
    ?? (view === null || view.status === "connecting" ? "Nexus につないでいます…"
      : view.status === "unsupported" ? closedText("not_supported")
        : closed ? closedText(view.closed_reason) : null);
  if (!text) return null;
  return (
    <p role={error ? "alert" : "status"} className={`px-4 py-2 text-xs ${error ? "text-warn" : "text-subtle"}`}>
      {text}{(error || closed) && <button type="button" onClick={onReload} className="ml-2 underline">読み直す</button>}
    </p>
  );
}

const SENT_LABEL: Record<TrackedRequest["kind"], string> = { message: "送った文", reply: "答え", interrupt: "「止める」", end: "「終える」" };

/** 届いた物は会話に出るので消す。質問への答えは、その質問の所に出す。 */
function SentList({ items, onDismiss }: { items: TrackedRequest[]; onDismiss: (requestId: string) => void }) {
  const shown = items.filter((item) => item.kind !== "reply" && item.result !== "accepted");
  if (shown.length === 0) return null;
  return (
    <ul aria-label="送った物の様子" className="shrink-0 space-y-1 border-t border-border px-4 py-2 text-xs">
      {shown.map((item) => (
        <li key={item.requestId} className={item.result === "pending" ? "text-subtle" : "text-warn"}>
          <span>{SENT_LABEL[item.kind]}: {item.result === "pending" ? "送っています…" : item.result === "unknown" ? "届いたか分かりません。" : rejectedText(item.reason)}</span>
          {item.result !== "pending" && <button type="button" onClick={() => onDismiss(item.requestId)} className="ml-2 underline">閉じる</button>}
          {item.text && <div className="max-h-24 overflow-y-auto whitespace-pre-wrap break-words text-subtle">{item.text}</div>}
        </li>
      ))}
    </ul>
  );
}
