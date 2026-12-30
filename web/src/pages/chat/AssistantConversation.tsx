import { useRef, useState } from "react";
import { isCancelled, useVisiblePolling } from "../../hooks/useVisiblePolling.js";
import { CcError, isDeliveryUncertain } from "../../lib/cc-request.js";
import { RequestIds } from "../../lib/request-id.js";
import { ChatInput } from "../session-chat/ChatInput.js";
import { MessageItem } from "../session-chat/MessageItem.js";
import { chatApi, type AssistantMessage, type AssistantThread } from "./chat-api.js";
import { assistantToMessage } from "./chat-messages.js";
import { chatErrorText, UNCERTAIN_TEXT } from "./chat-text.js";
import { ConversationHeader } from "./ConversationHeader.js";
import { ConversationLog } from "./ConversationLog.js";

const BUSY_INTERVAL_MS = 1_500;
const IDLE_INTERVAL_MS = 10_000;
const RETRY_MS = 5_000;
const notUsed = async () => undefined;
const said = (messages: AssistantMessage[], text: string) => messages.filter((message) => message.role === "user" && message.text === text).length;

/** @implements spec/feature/cc-web-screens.md — Cc の AI との会話 */
export function AssistantConversation({ threadId, unavailable, onRemoved }: {
  threadId: string;
  /** 使えない理由。null なら話せる。 */
  unavailable: string | null;
  onRemoved: () => void;
}) {
  const [thread, setThread] = useState<AssistantThread | null>(null);
  const [messages, setMessages] = useState<AssistantMessage[]>([]);
  const [error, setError] = useState<string | null>(null);
  const [removing, setRemoving] = useState(false);
  const ids = useRef(new RequestIds());
  /** 届いたか分からない文と、そのとき会話に出ていた同じ文の数。増えたら届いている。 */
  const uncertain = useRef(new Map<string, number>());

  const reload = useVisiblePolling(async (signal) => {
    try {
      const next = await chatApi.thread(threadId, signal);
      if (isCancelled(signal)) return null;
      setThread(next.thread);
      setMessages(next.messages);
      for (const [text, before] of uncertain.current) {
        if (said(next.messages, text) <= before) continue;
        uncertain.current.delete(text);
        ids.current.settle(text);
      }
      setError(null);
      return next.thread.busy ? BUSY_INTERVAL_MS : IDLE_INTERVAL_MS;
    } catch (cause) {
      if (isCancelled(signal)) return null;
      setError(chatErrorText(cause));
      return cause instanceof CcError && cause.status < 500 && cause.status !== 429 ? null : RETRY_MS;
    }
  });

  const submit = async (text: string): Promise<string | null> => {
    const requestId = ids.current.take(text);
    try {
      await chatApi.sendToAssistant(threadId, requestId, text);
      ids.current.settle(text);
      setThread((current) => current && { ...current, busy: true });
      return null;
    } catch (cause) {
      if (isDeliveryUncertain(cause)) {
        if (!uncertain.current.has(text)) uncertain.current.set(text, said(messages, text));
        return UNCERTAIN_TEXT;
      }
      ids.current.settle(text);
      return chatErrorText(cause);
    } finally {
      reload();
    }
  };
  const remove = async () => {
    if (!window.confirm("この会話を消しますか？ 元に戻せません。")) return;
    setRemoving(true);
    try {
      await chatApi.removeThread(threadId);
      onRemoved();
    } catch (cause) {
      setError(chatErrorText(cause));
      setRemoving(false);
    }
  };

  return (
    <section aria-label="Cc の AI との会話" className="flex min-h-0 min-w-0 flex-1 flex-col overflow-hidden">
      <ConversationHeader title={thread?.title || "新しい会話"} note="Cc の AI · 頼んだ作業は、人がカードで承認するまで始まりません">
        <button type="button" disabled={removing || !thread} onClick={() => void remove()}
          className="rounded border border-danger/60 px-2 py-1 text-xs text-danger disabled:opacity-50">消す</button>
      </ConversationHeader>
      <ConversationLog version={messages}>
        {thread && messages.length === 0 && <p className="text-sm text-subtle">今の作業・カード・使用量の様子を聞いたり、作業を頼んだりできます。</p>}
        {messages.map((message, index) => (
          <div key={message.id}>
            <MessageItem message={assistantToMessage(message, index)} onAnswer={notUsed} onPermission={notUsed} />
            {!!message.operations?.length && (
              <p className="mt-1 px-2 text-xs text-subtle">
                使った操作: {message.operations.map((operation) => `${operation.name}${operation.ok ? "" : " (失敗)"}`).join("、")}
              </p>
            )}
          </div>
        ))}
        {thread?.busy && <p role="status" className="px-2 text-sm text-subtle">考えています…</p>}
      </ConversationLog>
      {error && <p role="alert" className="px-4 py-2 text-xs text-warn">{error}<button type="button" onClick={reload} className="ml-2 underline">読み直す</button></p>}
      {unavailable && <p role="status" className="px-4 py-2 text-xs text-warn">{unavailable}</p>}
      <ChatInput onSubmit={submit} disabled={!thread || thread.busy || unavailable !== null || removing} emojiPicker={false} placeholder="Cc の AI に聞く・頼む" />
    </section>
  );
}
