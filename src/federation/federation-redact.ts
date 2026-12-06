/**
 * 連合で拠点の外 (本社・他の拠点) へ出す本文の伏せ字 (純関数)。
 *
 * 共通の伏せ字 (shared/redact-secrets.ts) に、 拠点の中身を読む経路 (調査の結果・セッションの発言) で
 * 混ざりやすい鍵の形を足す。 秘密を出さない一次の担保は、 読取ガードと送る項目の限定の側にある。 これは保険。
 *
 * @implements spec/feature/federation-link.md §拠点間ワンショット調査 (SPEC-FED-INQUIRY)
 */
import { redactSecrets } from "../shared/redact-secrets.js";

const EXTRA_PATTERNS: ReadonlyArray<[RegExp, string]> = [
  // PEM の秘密鍵 (終わりの行が切れていても伏せる)。
  [/-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----[\s\S]*?(?:-----END [A-Z0-9 ]*PRIVATE KEY-----|$)/g, "[REDACTED PRIVATE KEY]"],
  // AWS のアクセスキー ID。
  [/\b(?:AKIA|ASIA)[0-9A-Z]{16}\b/g, "[REDACTED]"],
  // Google の API キー。
  [/\bAIza[0-9A-Za-z_-]{35}\b/g, "[REDACTED]"],
  // JWT。
  [/\beyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\b/g, "[REDACTED JWT]"],
  // Discord の webhook URL (ID とトークンを含む)。
  [/https:\/\/(?:ptb\.|canary\.)?discord(?:app)?\.com\/api\/webhooks\/\d+\/[A-Za-z0-9_-]+/gi, "[REDACTED DISCORD WEBHOOK]"],
  // Discord の Bot トークン。
  [/\b[MNO][A-Za-z\d_-]{23,27}\.[A-Za-z\d_-]{6}\.[A-Za-z\d_-]{27,40}\b/g, "[REDACTED]"],
  // 接続文字列の利用者名とパスワード (scheme://user:pass@host)。
  [/\b([a-z][a-z0-9+.-]*:\/\/)[^\s:@/]+:[^\s@/]+@/gi, "$1[REDACTED]@"],
];

function escapeRegExp(value: string): string {
  return value.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
}

/**
 * 拠点の作業ディレクトリの絶対パスを `<workspace>` に置き換える。 区切りは `/`・`\`・JSON でエスケープされた `\\` の
 * どれでも当て、 大文字小文字は区別しない (Windows のパスは大文字小文字を区別しないため)。
 */
export function maskWorkspacePath(text: string, cwd: string | null | undefined): string {
  const root = cwd?.trim().replace(/[\\/]+$/, "");
  if (!root) return text;
  const segments = root.split(/[\\/]+/).map(escapeRegExp);
  const leading = /^[\\/]/.test(root) ? "(?:/|\\\\{1,2})" : "";
  const pattern = new RegExp(leading + segments.filter((segment, index) => index > 0 || segment !== "").join("(?:/|\\\\{1,2})"), "gi");
  return text.replace(pattern, "<workspace>");
}

/** 拠点の外へ出す本文の伏せ字。 cwd を渡せば作業ディレクトリのパスも伏せる。 */
export function redactFederationText(text: string, cwd?: string | null): string {
  let redacted = redactSecrets(text);
  for (const [pattern, replacement] of EXTRA_PATTERNS) redacted = redacted.replace(pattern, replacement);
  return maskWorkspacePath(redacted, cwd);
}
