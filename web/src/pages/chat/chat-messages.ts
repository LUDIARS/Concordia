/** 会話の文を、既存の部品 (MessageItem) が描ける形へ移す純関数と、届いた分の重ね方。 */
import type { SessionMessage } from "../../api.js";
import type { AssistantMessage, LiveMessage, SessionPage } from "./chat-api.js";

/** 開いたままの画面が重くならないように、覚えておく文の数。 */
const KEEP_MESSAGES = 1_000;

/** 同じ id は rev の大きい方、並びは seq。何も変わらなければ同じ配列を返す。 */
export function applyPage(current: LiveMessage[], page: Pick<SessionPage, "reset" | "messages">): LiveMessage[] {
  if (!page.reset && page.messages.length === 0) return current;
  const byId = new Map((page.reset ? [] : current).map((message) => [message.id, message]));
  for (const message of page.messages) {
    const known = byId.get(message.id);
    if (!known || message.rev > known.rev) byId.set(message.id, message);
  }
  return [...byId.values()].sort((a, b) => a.seq - b.seq).slice(-KEEP_MESSAGES);
}

function seconds(at: number | string): number {
  const ms = typeof at === "number" ? at : Date.parse(at);
  return Number.isFinite(ms) && Math.abs(ms) < 8.64e15 ? ms / 1000 : 0;
}

type Shown = Pick<SessionMessage, "author_type" | "author_label" | "content"> & { metadata?: Record<string, unknown> };

function toMessage(id: number, at: number | string, shown: Shown): SessionMessage {
  return {
    id, session_id: "", ts: seconds(at), edited_ts: null, author_platform: null, embeds: null, components: null,
    attachments: null, reference_id: null, dedupe_key: null, ...shown,
    // 本文が「[Cc」で始まっても、Cc が差し込んだ文に見せかけられないようにする。
    metadata: { ...shown.metadata, inject_is_cc: false },
  };
}

const ROLE_LABEL: Record<string, string> = { user: "あなた", assistant: "AI", thinking: "AI", task: "作業", system: "お知らせ" };

/** 質問と許可は PromptCard が描くので、ここには来ない。 */
export function liveToMessage(message: LiveMessage): SessionMessage {
  if (message.role === "tool") {
    const name = message.tool?.name || "道具";
    const summary = message.tool?.summary || message.text;
    if (message.tool?.ok === false) {
      return toMessage(message.seq, message.created_at, {
        author_type: "tool", author_label: "道具", content: `${name} が失敗しました`,
        metadata: { is_error: true, failure: { tool: name, command: summary, error: message.tool.error ?? "" } },
      });
    }
    return toMessage(message.seq, message.created_at, { author_type: "tool", author_label: "道具", content: summary ? `${name}: ${summary}` : name });
  }
  const author = message.role === "user" || message.role === "assistant" || message.role === "thinking" ? message.role : "system";
  return toMessage(message.seq, message.created_at, { author_type: author, author_label: ROLE_LABEL[message.role] ?? "お知らせ", content: message.text });
}

export function assistantToMessage(message: AssistantMessage, index: number): SessionMessage {
  const author = message.role === "user" || message.role === "assistant" ? message.role : "system";
  return toMessage(index, message.created_at, {
    author_type: author, author_label: author === "assistant" ? "Cc の AI" : ROLE_LABEL[author] ?? "お知らせ", content: message.text,
  });
}
