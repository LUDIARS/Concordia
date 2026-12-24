/**
 * 判断カードの答えの欄。選択肢があればボタン、無ければ短い文。
 * @implements spec/feature/cc-web-screens.md — 判断カードに答える
 */
import { useRef, useState } from "react";
import { explainError, isDeliveryUncertain } from "../../lib/cc-request.js";
import { ANSWER_ERRORS, ANSWER_MAX_CHARS, answerForm, approvalAnswer, CONDITION_MAX_CHARS, DECLINE_ANSWER, postCardAnswer } from "./card-answer.js";
import type { ControlCardView } from "./controlApi.js";

export function CardAnswer({ card, onAnswered }: { card: ControlCardView; onAnswered: () => void }) {
  const form = answerForm(card);
  const [text, setText] = useState("");
  const [busy, setBusy] = useState(false);
  const [sent, setSent] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const lock = useRef(false);
  if (!form) return null;
  if (form.kind === "blocked") return <p className="text-sm text-subtle">{form.why}</p>;

  const send = async (answer: string, confirm: string | undefined) => {
    if (lock.current || (confirm && !window.confirm(`${confirm}\n\n${answer}`))) return;
    lock.current = true;
    setBusy(true);
    setError(null);
    try {
      await postCardAnswer(card.id, answer);
      setSent(answer);
      setText("");
      onAnswered();
    } catch (cause) {
      setError(isDeliveryUncertain(cause) ? "答えが届いたか分かりません。カードが残っていたら、答え直してください。" : explainError(cause, ANSWER_ERRORS));
    } finally {
      lock.current = false;
      setBusy(false);
    }
  };

  return (
    <div role="group" aria-label="カードに答える" className="space-y-2 rounded border border-border bg-surface/40 p-2 text-sm">
      {form.kind === "options" ? (
        <div className="flex flex-wrap gap-2">
          {form.options.map((option) => (
            <button key={option.label} type="button" disabled={busy || sent !== null} onClick={() => void send(option.label, option.confirm)}
              className="rounded border border-border px-3 py-1 hover:bg-muted disabled:opacity-50">{option.label}</button>
          ))}
        </div>
      ) : form.kind === "approval" ? (
        <div className="space-y-2">
          <textarea aria-label="承認の条件" value={text} rows={2} maxLength={CONDITION_MAX_CHARS} disabled={busy || sent !== null} onChange={(event) => setText(event.target.value)}
            placeholder="条件があれば書く (任意)" className="w-full rounded border border-border bg-bg px-2 py-1" />
          <div className="flex flex-wrap gap-2">
            <button type="button" disabled={busy || sent !== null} onClick={() => void send(approvalAnswer(text), form.confirm)}
              className="rounded bg-accent px-3 py-1 text-white disabled:opacity-50">{text.trim() ? "条件付きで承認" : "承認"}</button>
            <button type="button" disabled={busy || sent !== null || text.trim() !== ""} onClick={() => void send(DECLINE_ANSWER, undefined)}
              className="rounded border border-border px-3 py-1 hover:bg-muted disabled:opacity-50">断る</button>
          </div>
        </div>
      ) : (
        <form className="flex flex-wrap items-end gap-2" onSubmit={(event) => {
          event.preventDefault();
          if (text.trim()) void send(text.trim(), form.confirm);
        }}>
          <textarea aria-label="カードへの答え" value={text} rows={2} maxLength={ANSWER_MAX_CHARS} disabled={busy} onChange={(event) => setText(event.target.value)}
            placeholder="答えを短く書く" className="min-w-0 flex-1 rounded border border-border bg-bg px-2 py-1" />
          <button type="submit" disabled={busy || !text.trim()} className="rounded bg-accent px-3 py-1 text-white disabled:opacity-50">答える</button>
        </form>
      )}
      <p className="text-xs text-subtle">{form.who}</p>
      {sent !== null && (
        <p role="status" className="whitespace-pre-wrap break-words text-xs text-ok">
          答えを送りました: {sent}{form.kind === "text" && "\nNexus が受け取るとカードが閉じます。その前なら、答え直すと上書きします。"}
        </p>
      )}
      {error && <p role="alert" className="text-xs text-danger">{error}</p>}
    </div>
  );
}
