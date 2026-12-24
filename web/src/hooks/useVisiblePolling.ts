import { useCallback, useEffect, useRef } from "react";

const REQUEST_TIMEOUT_MS = 20_000;
const RETRY_AFTER_THROW_MS = 5_000;

/** 画面が閉じた・隠れたための中断か (時間切れは失敗として扱う)。 */
export function isCancelled(signal: AbortSignal): boolean {
  return signal.aborted && (signal.reason as { name?: unknown } | undefined)?.name !== "TimeoutError";
}

/**
 * 見えている間だけ読み続ける。隠れたタブ・離れたページでは、次の読みも途中の読みも止める。
 * 読みは 1 つずつで、`load` が返した ms の後に次を読む。null なら `reload` か、また見えるまで読まない。
 *
 * @implements spec/feature/cc-web-screens.md — 開いている間だけ読む
 */
export function useVisiblePolling(load: (signal: AbortSignal) => Promise<number | null>, enabled = true): () => void {
  const loadRef = useRef(load);
  loadRef.current = load;
  const startRef = useRef<() => void>(() => undefined);

  useEffect(() => {
    if (!enabled) return;
    let timer: ReturnType<typeof setTimeout> | undefined;
    let controller: AbortController | null = null;
    const stop = () => {
      clearTimeout(timer);
      controller?.abort();
      controller = null;
    };
    const start = async () => {
      stop();
      if (document.visibilityState === "hidden") return;
      const current = new AbortController();
      controller = current;
      const timeout = setTimeout(() => current.abort(new DOMException("timeout", "TimeoutError")), REQUEST_TIMEOUT_MS);
      let next: number | null = RETRY_AFTER_THROW_MS;
      try {
        next = await loadRef.current(current.signal);
      } catch {
        // 失敗の見せ方は load が決める。ここでは間を空けて読み直すだけ。
      } finally {
        clearTimeout(timeout);
      }
      if (controller !== current) return;
      if (next !== null) timer = setTimeout(() => void start(), next);
    };
    const onVisibility = () => {
      if (document.visibilityState === "hidden") stop();
      else void start();
    };
    startRef.current = () => void start();
    document.addEventListener("visibilitychange", onVisibility);
    void start();
    return () => {
      startRef.current = () => undefined;
      document.removeEventListener("visibilitychange", onVisibility);
      stop();
    };
  }, [enabled]);

  return useCallback(() => startRef.current(), []);
}
