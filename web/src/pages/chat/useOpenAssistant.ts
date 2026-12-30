import { useCallback, useRef, useState } from "react";
import { isCancelled, useVisiblePolling } from "../../hooks/useVisiblePolling.js";
import { CcError, isDeliveryUncertain } from "../../lib/cc-request.js";
import { RequestIds } from "../../lib/request-id.js";
import { chatApi, type SentRequest } from "./chat-api.js";
import { chatErrorText, openFailedText } from "./chat-text.js";

const RESULT_INTERVAL_MS = 1_000;
const NOT_KNOWN = "会話を開けたか分かりません。一覧を確かめてください。";

/**
 * Cc の AI との会話を、自分の Nexus に開いてもらう。開けたら `onOpened` を 1 度だけ呼ぶ。
 * 届いたか分からないときに押し直しても、同じ印を使うので 2 つは開かない。
 *
 * @implements spec/feature/cc-web-screens.md — Cc の AI との会話
 */
export function useOpenAssistant(onOpened: (site: string, run: string) => void) {
  const [waitingId, setWaitingId] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const ids = useRef(new RequestIds());
  const lock = useRef(false);

  const finish = (text: string | null) => {
    lock.current = false;
    setWaitingId(null);
    setError(text);
  };
  /** まだ答えが無ければ false。 */
  const settle = (answer: SentRequest): boolean => {
    if (answer.result === "pending") return false;
    ids.current.settle("open");
    const opened = answer.result === "accepted" && answer.site_id && answer.run_id;
    finish(opened ? null : answer.result === "accepted" ? NOT_KNOWN : openFailedText(answer.reason));
    if (opened) onOpened(answer.site_id!, answer.run_id!);
    return true;
  };

  useVisiblePolling(async (signal) => {
    if (waitingId === null) return null;
    try {
      const answer = await chatApi.request(waitingId, signal);
      if (isCancelled(signal) || settle(answer)) return null;
    } catch (cause) {
      if (isCancelled(signal)) return null;
      if (cause instanceof CcError && cause.status === 404) {
        // Cc が覚えていない (再起動など)。開いたかどうかは、もう分からない。
        ids.current.settle("open");
        finish(NOT_KNOWN);
        return null;
      }
    }
    return RESULT_INTERVAL_MS;
  }, waitingId !== null);

  const open = useCallback(async () => {
    if (lock.current) return;
    lock.current = true;
    setError(null);
    const requestId = ids.current.take("open");
    try {
      await chatApi.openAssistant(requestId);
      setWaitingId(requestId);
    } catch (cause) {
      const uncertain = isDeliveryUncertain(cause);
      if (!uncertain) ids.current.settle("open");
      finish(uncertain ? NOT_KNOWN : chatErrorText(cause));
    }
  }, []);
  return { open: () => void open(), waiting: waitingId !== null, error };
}
