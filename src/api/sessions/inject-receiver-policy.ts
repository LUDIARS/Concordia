/**
 * inject を受け取れる相手がいるかの判定 (純関数)。
 *
 * Lictor が包んだセッションは、 Concordia との WebSocket だけで inject を受け取る。
 * その socket が 1 本も無いときに emit しても誰にも届かないので、 送り手
 * (Discord の受け口・API 呼び出し元) に「届いていない」と返す。
 *
 * Lictor 以外のセッション (hook 観測だけのセッション等) は別の経路を持ちうるので、
 * ここでは判定せず従来どおり通す。
 */
export type InjectReceiverDecision = "deliver" | "not_connected";

/** 409 応答の error 値。 Discord の受け口はこの値で返信文を選ぶ。 */
export const SESSION_NOT_CONNECTED_ERROR = "session_not_connected";

export function isLictorWrapped(metadata: string | null | undefined): boolean {
  if (!metadata) return false;
  try {
    const parsed = JSON.parse(metadata) as unknown;
    return !!parsed && typeof parsed === "object" && !Array.isArray(parsed)
      && (parsed as Record<string, unknown>).wrapped_by === "lictor";
  } catch {
    return false;
  }
}

export function decideInjectReceiver(input: {
  metadata: string | null | undefined;
  hasReceiver: boolean;
}): InjectReceiverDecision {
  if (input.hasReceiver) return "deliver";
  return isLictorWrapped(input.metadata) ? "not_connected" : "deliver";
}
