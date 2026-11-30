import { SESSION_NOT_CONNECTED_ERROR } from "../api/sessions/inject-receiver-policy.js";

/**
 * Discord の指示をセッションへ渡せなかったときの返信文 (HTTP 応答があった失敗)。
 *
 * 受け手のいないセッション (Lictor と Concordia の WebSocket が切れている) は、
 * 人が見て次の手を取れるよう、 何が起きていてどうすれば戻るかを書く。
 */
export function injectHttpFailureReply(status: number, error?: string): string {
  if (status === 409 && error === SESSION_NOT_CONNECTED_ERROR) {
    return "このセッションには届いていません。セッションと Concordia の接続が切れています。"
      + "端末に直接入力するか、セッションを再起動してください。";
  }
  return `inject failed (${status})`;
}
