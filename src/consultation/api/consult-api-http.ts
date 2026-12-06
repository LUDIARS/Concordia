/**
 * 相談の API 呼び出しの HTTP (adapter)。 混雑 (429)・一時的な失敗 (5xx) は 2 回まで待って送り直す
 * (公式 SDK の既定の再試行と同じ回数)。 キーは呼び出し側が組み立てた header にだけ入り、 ここでは記録しない。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §5
 */

export interface ConsultHttpResult {
  status: number;
  body: unknown;
}

export type ConsultFetch = (url: string, init: RequestInit) => Promise<Response>;

const MAX_RETRIES = 2;
const MAX_WAIT_MS = 30_000;
/** 1 回の呼び出しの上限 (Web 検索・取得を含むターンは長くなる)。 */
export const CONSULT_REQUEST_TIMEOUT_MS = 10 * 60_000;

function retryable(status: number): boolean {
  return status === 429 || status >= 500;
}

function waitMs(response: Response, attempt: number): number {
  const header = Number(response.headers.get("retry-after"));
  const ms = Number.isFinite(header) && header > 0 ? header * 1000 : 1000 * 2 ** attempt;
  return Math.min(ms, MAX_WAIT_MS);
}

function sleep(ms: number, signal: AbortSignal): Promise<void> {
  return new Promise((resolve, reject) => {
    if (signal.aborted) return reject(signal.reason);
    const timer = setTimeout(() => { signal.removeEventListener("abort", onAbort); resolve(); }, ms);
    const onAbort = () => { clearTimeout(timer); reject(signal.reason); };
    signal.addEventListener("abort", onAbort, { once: true });
  });
}

export async function postConsultJson(input: {
  url: string;
  headers: Record<string, string>;
  body: unknown;
  signal: AbortSignal;
  fetcher?: ConsultFetch;
}): Promise<ConsultHttpResult> {
  const fetcher = input.fetcher ?? fetch;
  const signal = AbortSignal.any([input.signal, AbortSignal.timeout(CONSULT_REQUEST_TIMEOUT_MS)]);
  const payload = JSON.stringify(input.body);
  for (let attempt = 0; ; attempt += 1) {
    const response = await fetcher(input.url, {
      method: "POST",
      redirect: "error",
      signal,
      headers: { "content-type": "application/json", ...input.headers },
      body: payload,
    });
    if (retryable(response.status) && attempt < MAX_RETRIES) {
      await response.body?.cancel().catch(() => {});
      await sleep(waitMs(response, attempt), signal);
      continue;
    }
    const text = await response.text();
    let body: unknown = null;
    try { body = text ? JSON.parse(text) as unknown : null; } catch { body = null; }
    return { status: response.status, body };
  }
}

/** 失敗の応答から、 キーや本文を含まない識別子だけを取り出す (例 `http_401:authentication_error`)。 */
export function consultHttpErrorDetail(result: ConsultHttpResult): string {
  const error = result.body && typeof result.body === "object" ? (result.body as { error?: unknown }).error : null;
  const type = error && typeof error === "object" ? (error as { type?: unknown; code?: unknown }).type ?? (error as { code?: unknown }).code : null;
  const safeType = typeof type === "string" && /^[a-z0-9_.-]{1,64}$/i.test(type) ? `:${type}` : "";
  return `http_${result.status}${safeType}`;
}
