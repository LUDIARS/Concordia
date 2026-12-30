import { useCallback, useRef, useState } from "react";
import { useVisiblePolling, isCancelled } from "../../hooks/useVisiblePolling.js";
import { CcError, isDeliveryUncertain } from "../../lib/cc-request.js";
import { RequestIds } from "../../lib/request-id.js";
import { chatApi, type RequestResult, type SentRequest } from "./chat-api.js";
import { chatErrorText, UNCERTAIN_TEXT } from "./chat-text.js";

const RESULT_INTERVAL_MS = 1_000;
/** これだけ聞いても返事が無ければ「届いたか分からない」にする。 */
const MAX_RESULT_READS = 40;

export interface TrackedRequest {
  requestId: string;
  kind: "message" | "reply" | "interrupt" | "end";
  /** 送った文 (届かなかったときに見せる。画面を閉じれば消える)。 */
  text: string;
  promptId: string | null;
  result: RequestResult;
  reason: string | null;
  reads: number;
}

export interface OutgoingRequest {
  kind: TrackedRequest["kind"];
  text: string;
  promptId?: string;
  post: (requestId: string) => Promise<SentRequest>;
}

/**
 * セッションへ送った物の結果を追う。勝手に送り直さない。
 * 届いたか分からないまま人が同じ物を送り直したときは、同じ印を使って 2 度行われないようにする。
 */
export function useSessionRequests() {
  const [items, setItems] = useState<TrackedRequest[]>([]);
  const itemsRef = useRef(items);
  const ids = useRef(new RequestIds());
  const sending = useRef(new Set<string>());

  const update = useCallback((change: (current: TrackedRequest[]) => TrackedRequest[]) => {
    itemsRef.current = change(itemsRef.current);
    setItems(itemsRef.current);
  }, []);

  const pending = items.some((item) => item.result === "pending");
  useVisiblePolling(async (signal) => {
    for (const item of itemsRef.current.filter((candidate) => candidate.result === "pending")) {
      let next: Pick<TrackedRequest, "result" | "reason">;
      try {
        const answer = await chatApi.request(item.requestId, signal);
        next = { result: answer.result, reason: answer.reason ?? null };
      } catch (error) {
        if (isCancelled(signal)) return null;
        // Cc が覚えていない (再起動など)。渡したかどうかは、もう分からない。
        next = { result: error instanceof CcError && error.status === 404 ? "unknown" : "pending", reason: null };
      }
      if (isCancelled(signal)) return null;
      const reads = item.reads + 1;
      if (next.result === "pending" && reads >= MAX_RESULT_READS) next = { result: "unknown", reason: null };
      update((current) => current.map((candidate) => candidate.requestId === item.requestId ? { ...candidate, ...next, reads } : candidate));
    }
    return RESULT_INTERVAL_MS;
  }, pending);

  /** 送れなければ、画面に出す文を返す。 */
  const send = useCallback(async ({ kind, text, promptId, post }: OutgoingRequest): Promise<string | null> => {
    const place = `${kind}:${promptId ?? ""}`;
    if (sending.current.has(place)) return "送っている途中です。";
    sending.current.add(place);
    const key = `${place}:${text}`;
    const requestId = ids.current.take(key);
    try {
      const answer = await post(requestId);
      ids.current.settle(key);
      const sent: TrackedRequest = { requestId, kind, text, promptId: promptId ?? null, result: answer.result ?? "pending", reason: answer.reason ?? null, reads: 0 };
      update((current) => [...current.filter((item) => item.requestId !== requestId && !(promptId && item.promptId === promptId)), sent]);
      return null;
    } catch (error) {
      if (isDeliveryUncertain(error)) return UNCERTAIN_TEXT;
      ids.current.settle(key);
      return chatErrorText(error);
    } finally {
      sending.current.delete(place);
    }
  }, [update]);

  const dismiss = useCallback((requestId: string) => update((current) => current.filter((item) => item.requestId !== requestId)), [update]);
  return { items, send, dismiss };
}
