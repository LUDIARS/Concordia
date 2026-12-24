/**
 * C++ 版の Cc の口を呼ぶ共通の関数。失敗は `CcError` にして、画面に出せる短い文と理由の語を持たせる。
 *
 * @implements spec/feature/cc-web-screens.md — 失敗の見せ方
 */
import { adminTokenHeaders, sendWithAdminToken } from "./admin-token.js";

export interface CcRequest {
  method?: "GET" | "POST" | "PUT" | "DELETE";
  body?: unknown;
  signal?: AbortSignal;
  /** saved: 覚えている管理トークンを付ける。ask: 要ると言われたら入力を求める。省くと付けない。 */
  admin?: "saved" | "ask";
}

/** 答える期限が過ぎただけで、Cc の側の仕事は続く (`503 handler_timeout`)。 */
export const RESULT_UNKNOWN = "結果が分かりません。作業は続いているかもしれません。もう一度送る前に、一覧で確かめてください。";

const COMMON_REASONS: Record<string, string> = {
  admin_token_required: "管理トークンが要ります。",
  admin_token_mismatch: "管理トークンが違います。",
  admin_token_not_configured: "Cc に管理トークンが設定されていないので、できません。",
  loopback_only: "サインインした管理者か、Cc と同じ機械の画面からだけ使えます。",
  not_found: "見つかりません。この Cc には、まだこの機能が無いかもしれません。",
  invalid_body: "入れた内容の形が合いません。",
  handler_timeout: RESULT_UNKNOWN,
};

export class CcError extends Error {
  constructor(readonly status: number, readonly code: string | null, readonly reason: string | null, message: string) {
    super(message);
    this.name = "CcError";
  }
}

export async function ccRequest<T>(path: string, init: CcRequest = {}): Promise<T> {
  const send = (admin: Record<string, string>) => fetch(path, {
    method: init.method ?? "GET",
    cache: "no-store",
    signal: init.signal,
    headers: { ...(init.body === undefined ? {} : { "content-type": "application/json" }), ...admin },
    body: init.body === undefined ? undefined : JSON.stringify(init.body),
  });
  const response = init.admin === "ask" ? await sendWithAdminToken(send) : await send(init.admin === "saved" ? adminTokenHeaders() : {});
  if (response.ok) return await response.json() as T;
  const body = await response.json().catch(() => null) as { error?: unknown; reason?: unknown; detail?: unknown } | null;
  const code = typeof body?.error === "string" ? body.error : null;
  const text = (value: unknown) => typeof value === "string" && value ? value : null;
  throw new CcError(response.status, code, text(body?.reason) ?? text(body?.detail), describe(response.status, code));
}

function describe(status: number, code: string | null): string {
  if (code && Object.hasOwn(COMMON_REASONS, code)) return COMMON_REASONS[code]!;
  if (code && /[^\x00-\x7f]/.test(code)) return code; // 日本語の文で返す口は、そのまま見せる
  if (status === 404) return COMMON_REASONS.not_found!;
  return code ? `できませんでした (${code})。` : `できませんでした (HTTP ${status})。`;
}

/** 画面に出す 1 行。`reasons` は、その画面だけの理由の語。 */
export function explainError(error: unknown, reasons: Record<string, string> = {}): string {
  if (error instanceof CcError) return error.code && Object.hasOwn(reasons, error.code) ? reasons[error.code]! : error.message;
  if (error instanceof DOMException && error.name === "TimeoutError") return "返事がありません。もう一度つなぎます。";
  return error instanceof TypeError ? "Cc につながりません。" : error instanceof Error ? error.message : String(error);
}

/** 書いた物が届いたか分からない失敗か (届く前に断られたのでない)。 */
export function isDeliveryUncertain(error: unknown): boolean {
  return !(error instanceof CcError) || (error.status >= 500 && !(error.status === 503 && error.code && error.code !== "handler_timeout"));
}

/** 管理トークンを入れれば通るかもしれない失敗か。 */
export function needsAdminToken(error: unknown): boolean {
  return error instanceof CcError && (error.code === "admin_token_required" || error.code === "admin_token_mismatch");
}
