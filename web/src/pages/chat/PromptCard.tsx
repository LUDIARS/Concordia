import { useState } from "react";
import { ChatMarkdown } from "../session-chat/ChatMarkdown.js";
import type { LiveMessage, PromptAnswer } from "./chat-api.js";
import { rejectedText } from "./chat-text.js";
import type { TrackedRequest } from "./useSessionRequests.js";

/**
 * 質問と許可。選択肢のボタンか、自由な文で答える。
 * @implements spec/feature/cc-web-screens.md — 質問と許可に答える
 */
export function PromptCard({ message, sent, disabled, onReply }: {
  message: LiveMessage;
  sent: TrackedRequest | undefined;
  disabled: boolean;
  onReply: (answer: PromptAnswer, label: string) => Promise<string | null>;
}) {
  const [selected, setSelected] = useState<ReadonlySet<number>>(new Set());
  const [text, setText] = useState("");
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const prompt = message.prompt;
  const waiting = busy || sent?.result === "pending";
  const done = prompt?.answered === true || sent?.result === "accepted" || (sent?.result === "rejected" && sent.reason === "already_answered");

  const reply = async (answer: PromptAnswer, label: string) => {
    if (waiting || done || disabled) return;
    setBusy(true);
    setError(null);
    try {
      setError(await onReply(answer, label));
    } finally {
      setBusy(false);
    }
  };
  const choose = (choices: number[]) => reply({ choices }, choices.map((index) => prompt?.options[index] ?? "").join("、"));
  const toggle = (index: number) => setSelected((current) => {
    const next = new Set(current);
    if (!next.delete(index)) next.add(index);
    return next;
  });

  const title = message.role === "permission" ? "許可の確認" : "質問";
  const locked = waiting || disabled;
  return (
    <article aria-label={title} className={`rounded border p-3 ${message.role === "permission" ? "border-danger/50" : "border-warn/50"}`}>
      <div className="mb-1 text-xs font-semibold text-subtle">{title}</div>
      <ChatMarkdown content={message.text} />
      {prompt && !done && (
        <div className="mt-3 space-y-2">
          <div className="flex flex-wrap gap-2">
            {prompt.options.map((option, index) => prompt.multiple ? (
              <label key={index} className="flex items-center gap-1 rounded border border-border px-2 py-1 text-sm">
                <input type="checkbox" checked={selected.has(index)} disabled={locked} onChange={() => toggle(index)} />
                {option}
              </label>
            ) : (
              <button key={index} type="button" disabled={locked} onClick={() => void choose([index])}
                className="rounded border border-border px-2 py-1 text-sm hover:bg-muted disabled:opacity-50">{option}</button>
            ))}
            {prompt.multiple && (
              <button type="button" disabled={locked || selected.size === 0} onClick={() => void choose([...selected].sort((a, b) => a - b))}
                className="rounded bg-accent px-2 py-1 text-sm text-white disabled:opacity-50">選んだ物で答える</button>
            )}
          </div>
          <form className="flex flex-wrap gap-2" onSubmit={(event) => {
            event.preventDefault();
            if (text.trim()) void reply({ text: text.trim() }, text.trim());
          }}>
            <input aria-label="文で答える" value={text} maxLength={8_000} disabled={locked} onChange={(event) => setText(event.target.value)}
              placeholder="ほかの答えを文で書く" className="min-w-0 flex-1 rounded border border-border bg-bg px-2 py-1 text-sm" />
            <button type="submit" disabled={locked || !text.trim()} className="rounded border border-border px-3 py-1 text-sm disabled:opacity-50">この文で答える</button>
          </form>
        </div>
      )}
      <PromptStatus done={done} sent={sent} waiting={waiting} error={error} />
    </article>
  );
}

function PromptStatus({ done, sent, waiting, error }: { done: boolean; sent: TrackedRequest | undefined; waiting: boolean; error: string | null }) {
  if (done) return <p className="mt-2 text-xs text-ok">答えました{sent?.result === "accepted" && sent.text ? `: ${sent.text}` : ""}</p>;
  if (waiting) return <p role="status" className="mt-2 text-xs text-subtle">答えを送っています…</p>;
  if (error) return <p role="alert" className="mt-2 text-xs text-danger">{error}</p>;
  if (sent?.result === "unknown") return <p role="alert" className="mt-2 text-xs text-warn">答えが届いたか分かりません。少し待って質問が残っていたら、答え直してください。</p>;
  if (sent?.result === "rejected") return <p role="alert" className="mt-2 text-xs text-danger">{rejectedText(sent.reason)}</p>;
  return null;
}
