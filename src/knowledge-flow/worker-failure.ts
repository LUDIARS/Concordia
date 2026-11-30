import { redactSecrets } from "../shared/redact-secrets.js";

/**
 * ワーカーのループで捕まえた失敗を 1 行のログにする。
 * 原因を追えるよう種類と内容を出し、 内容は資格情報らしき文字列を伏せてから出す。
 */
export function describeWorkerFailure(label: string, error: unknown): string {
    const detail = error instanceof Error ? `${error.name}: ${redactSecrets(error.message)}` : "unknown failure";
    return `${label}: ${detail.replace(/\r?\n/g, " ")}\n`;
}
