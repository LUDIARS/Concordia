/**
 * 返信と監査本文へ出す直前の伏せ字 (純関数)。 一次の防御は「秘密を読ませない」側にあり、
 * ここは取りこぼしへの保険。
 *
 * @implements CC-PSRUN-05
 */

import { redactSecrets } from "../shared/redact-secrets.js";

const MASK = "[REDACTED]";
/** これより短い値はふつうの語と区別できないので、値そのものの置換はしない。 */
const MIN_KNOWN_SECRET_LENGTH = 8;
const SECRET_NAME = "[\\w.-]*(?:token|secret|password|passwd|pwd|api[_-]?key|access[_-]?key|private[_-]?key|credential|connection[_-]?string)[\\w.-]*";

const PATTERNS: ReadonlyArray<readonly [RegExp, string]> = [
  // 秘密鍵ブロック。 終端が切れていても末尾まで伏せる。
  [/-----BEGIN [A-Z ]*PRIVATE KEY(?: BLOCK)?-----[\s\S]*?(?:-----END [A-Z ]*PRIVATE KEY(?: BLOCK)?-----|$)/g, MASK],
  [/\beyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\b/g, MASK],
  [/\bAKIA[0-9A-Z]{16}\b/g, MASK],
  [/\bAIza[0-9A-Za-z_-]{30,}\b/g, MASK],
  [/\b[A-Za-z0-9_-]{23,}\.[A-Za-z0-9_-]{6}\.[A-Za-z0-9_-]{27,}\b/g, MASK],
  [/\b(Basic|Bearer)\s+[A-Za-z0-9+/=_.-]{8,}/gi, `$1 ${MASK}`],
  [/\b([a-z][a-z0-9+.-]*:\/\/)[^/\s:@]+:[^/\s@]+@/gi, `$1${MASK}@`],
  [/https:\/\/(?:discord(?:app)?\.com\/api\/webhooks|hooks\.slack\.com\/services)\/\S+/gi, MASK],
  // `NAME=value` / `NAME : value`。
  [new RegExp(`(${SECRET_NAME}["']?\\s*[:=]\\s*)(?:"[^"\\r\\n]*"|'[^'\\r\\n]*'|[^\\s;,]+)`, "gi"), `$1${MASK}`],
  // Format-Table の 2 列表示 (`NAME    value`)。
  [new RegExp(`^(\\s*${SECRET_NAME}[ \\t]{2,})\\S.*$`, "gim"), `$1${MASK}`],
];

export function redactPowerShellText(text: string, knownSecrets: readonly string[] = []): string {
  let out = text;
  // 長い値から置換する (短い値が長い値の一部だと残りが漏れる)。
  for (const secret of [...knownSecrets].sort((a, b) => b.length - a.length)) {
    if (secret.length >= MIN_KNOWN_SECRET_LENGTH) out = out.split(secret).join(MASK);
  }
  for (const [pattern, replacement] of PATTERNS) out = out.replace(pattern, replacement);
  return redactSecrets(out);
}

const SECRET_ENV_NAME = /token|secret|passw|credential|api_?key|access_?key|private|cookie|connection_?string|webhook|_key$/i;

/** プロセスが持つ秘密らしい環境変数の値。 出力に混じったら値そのものを伏せる。 */
export function collectSecretEnvValues(env: NodeJS.ProcessEnv): string[] {
  return Object.entries(env)
    .filter(([name, value]) => SECRET_ENV_NAME.test(name) && (value?.length ?? 0) >= MIN_KNOWN_SECRET_LENGTH)
    .map(([, value]) => value!);
}
