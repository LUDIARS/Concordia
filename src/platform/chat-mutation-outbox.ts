import type { ChatMutationOutboxRepo } from "../db/chat-mutation-outbox-repo.js";

export interface ChatMutationOutboxHandle {
  /** 横取りを外し、 走っている再送の回を待つ (DB を閉じる前に呼ぶ)。 */
  stop(): Promise<void>;
}

export function installChatMutationOutbox(opts: {
  baseUrl: string;
  repo: ChatMutationOutboxRepo;
  retryMs?: number;
  fetchImpl?: typeof fetch;
  log?: { info: (message: string) => void; warn: (message: string) => void };
}): ChatMutationOutboxHandle {
  const baseUrl = opts.baseUrl.replace(/\/+$/, "");
  const nativeFetch = opts.fetchImpl ?? globalThis.fetch.bind(globalThis);
  const previousFetch = globalThis.fetch;
  let stopped = false;

  const wrappedFetch = async (input: string | URL | Request, init?: RequestInit): Promise<Response> => {
    const url = input instanceof Request ? input.url : String(input);
    const method = (init?.method ?? (input instanceof Request ? input.method : "GET")).toUpperCase();
    const isCoreMutation = url.startsWith(`${baseUrl}/`) && !["GET", "HEAD", "OPTIONS"].includes(method);
    try {
      return await nativeFetch(input, init);
    } catch (error) {
      if (!isCoreMutation || stopped) throw error;
      const bodyJson = typeof init?.body === "string" ? init.body : null;
      const path = url.slice(baseUrl.length);
      const id = await opts.repo.enqueue({ method, path, bodyJson });
      opts.log?.warn(`core unavailable; queued chat mutation id=${id} ${method} ${path}`);
      return new Response(
        JSON.stringify({ error: "core_unavailable_queued", queued: true, outbox_id: id }),
        { status: 503, headers: { "content-type": "application/json" } },
      );
    }
  };
  globalThis.fetch = wrappedFetch;

  // 前の回が DB や core を待っている間は次の回を飛ばす。
  let flushing: Promise<void> | null = null;
  const flush = (): Promise<void> => {
    if (stopped) return Promise.resolve();
    flushing ??= replay().catch((error: unknown) => {
      opts.log?.warn(`chat mutation replay failed: ${error instanceof Error ? error.message : String(error)}`);
    }).finally(() => { flushing = null; });
    return flushing;
  };
  const replay = async (): Promise<void> => {
    for (const row of await opts.repo.list()) {
      if (stopped) break;
      const headers: Record<string, string> = { "content-type": "application/json" };
      try {
        const response = await nativeFetch(`${baseUrl}${row.path}`, {
          method: row.method,
          headers,
          body: row.body_json ?? undefined,
        });
        if (response.ok) {
          await opts.repo.remove(row.id);
          opts.log?.info(`replayed chat mutation id=${row.id} ${row.method} ${row.path}`);
        } else if (response.status >= 400 && response.status < 500) {
          await opts.repo.remove(row.id);
          opts.log?.warn(`discarded non-retryable chat mutation id=${row.id} status=${response.status}`);
        } else {
          await opts.repo.markAttempt(row.id, `HTTP ${response.status}`);
        }
      } catch (error) {
        await opts.repo.markAttempt(row.id, error instanceof Error ? error.message : String(error));
        break;
      }
    }
  };
  const timer = setInterval(() => { void flush(); }, opts.retryMs ?? 3_000);
  timer.unref?.();
  void flush();

  return {
    async stop() {
      stopped = true;
      clearInterval(timer);
      if (globalThis.fetch === wrappedFetch) globalThis.fetch = previousFetch;
      await flushing;
    },
  };
}
