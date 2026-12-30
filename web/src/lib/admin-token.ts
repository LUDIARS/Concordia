/**
 * 管理操作 (設定の更新・社員名簿の更新) に付ける管理トークン (backend `src/admin/admin-actor.ts`)。
 *
 * Cc は loopback の API を AI セッションにも開いているので、 本人の操作であることを
 * 本人だけが知るトークンで示す (設計 v0.3 第 1 部 §6)。 トークンは Cc の env
 * `CONCORDIA_ADMIN_TOKEN` に持ち主が入れた値で、 WebUI はタブの間だけ (sessionStorage) 覚える。
 * サーバーが「無い / 違う」と返したときだけ入力を求め、 1 度だけ送り直す。
 */

export const ADMIN_TOKEN_HEADER = "x-concordia-admin-token";
const ADMIN_TOKEN_KEY = "concordia-admin-token";
/** 入力を求め直してよい拒否 (Cc 側が未設定の `admin_token_not_configured` は入力しても通らない)。 */
const RETRYABLE_CODES = new Set(["admin_token_required", "admin_token_mismatch"]);

let volatileToken: string | null = null;

export function readAdminToken(): string | null {
  try {
    return sessionStorage.getItem(ADMIN_TOKEN_KEY) || null;
  } catch {
    // Storage can be unavailable in hardened/private contexts; keep the token for this page only.
    return volatileToken;
  }
}

export function storeAdminToken(token: string | null): void {
  volatileToken = token;
  try {
    if (token) sessionStorage.setItem(ADMIN_TOKEN_KEY, token);
    else sessionStorage.removeItem(ADMIN_TOKEN_KEY);
  } catch {
    // Storage can be unavailable; the in-memory copy above is used instead.
  }
}

export function adminTokenHeaders(): Record<string, string> {
  const token = readAdminToken();
  return token ? { [ADMIN_TOKEN_HEADER]: token } : {};
}

async function rejectionCode(response: Response): Promise<string | null> {
  if (response.status !== 401 && response.status !== 403) return null;
  const body = await response.clone().json().catch(() => null) as { error?: unknown } | null;
  return typeof body?.error === "string" ? body.error : null;
}

function promptForAdminToken(): string | null {
  const value = window.prompt("管理トークンを入力してください (Cc の CONCORDIA_ADMIN_TOKEN に設定した値)");
  return value?.trim() || null;
}

/** 管理トークンを先に入れてもらう (断られずに空が返る読み口のため)。 入れたら true。 */
export function askAdminToken(): boolean {
  const token = promptForAdminToken();
  if (token) storeAdminToken(token);
  return token !== null;
}

/**
 * 管理トークンを付けて送る。 トークンが無い・違うと返されたら入力を求め、 1 度だけ送り直す。
 * @param send ヘッダーを受けて要求を送る関数。
 * @param ask トークンの入力 (テストで差し替える)。 null はキャンセル。
 */
export async function sendWithAdminToken(
  send: (headers: Record<string, string>) => Promise<Response>,
  ask: () => string | null = promptForAdminToken,
): Promise<Response> {
  const first = await send(adminTokenHeaders());
  const code = await rejectionCode(first);
  if (!code || !RETRYABLE_CODES.has(code)) return first;
  storeAdminToken(null);
  const token = ask();
  if (!token) return first;
  storeAdminToken(token);
  return send(adminTokenHeaders());
}

/**
 * Cc への書き込み。 どの口が管理トークンを求めるかを画面の側では持たず、 覚えていれば付け、
 * 求められたら入力してもらって 1 度だけ送り直す (断られた要求は何も変えていない)。
 */
export function sendWrite(path: string, init: { method: string; headers?: Record<string, string>; body?: string }): Promise<Response> {
  return sendWithAdminToken((adminHeaders) => fetch(path, { ...init, headers: { ...init.headers, ...adminHeaders } }));
}
