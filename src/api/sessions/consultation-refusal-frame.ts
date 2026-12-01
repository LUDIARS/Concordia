/**
 * 相談の安全判定が止めた transcript frame を、 中身を写さない固定の拒否 frame へ差し替える (純関数)。
 *
 * 拒否文は元の frame が最終回答のときだけ `final_answer` にする。 途中経過・ツール結果・thinking を
 * 止めた拒否文は `commentary` にして、 相談面への中継とターン終了 (完了通知・催促) を起こさない。
 * 監査記録と WebUI には、 どちらの phase でも残る。
 *
 * @implements SPEC-CONSULT-REFUSAL-PHASE
 */

export const CONSULTATION_REFUSAL_TEXT =
  "相談の情報保護のため、この出力を表示できません。管理者が監査記録を確認できます。";

export interface ConsultationRefusalFrame {
  kind: "text";
  payload: { role: "assistant"; text: string; phase: "final_answer" | "commentary" };
}

/** 会話の要約か、 phase が最終回答と明示された assistant の発言。 phase の無い発言は推測で補わない。 */
function isFinalAnswerFrame(kind: string, payload: unknown): boolean {
  if (kind === "summary") return true;
  if (kind !== "text" || !payload || typeof payload !== "object") return false;
  const value = payload as { role?: unknown; phase?: unknown };
  return value.role === "assistant" && value.phase === "final_answer";
}

/** 戻り値は元の frame から phase の判断だけを引き継ぐ。 本文や添付は一切写さない。 */
export function buildConsultationRefusalFrame(kind: string, payload: unknown): ConsultationRefusalFrame {
  return {
    kind: "text",
    payload: {
      role: "assistant",
      text: CONSULTATION_REFUSAL_TEXT,
      phase: isFinalAnswerFrame(kind, payload) ? "final_answer" : "commentary",
    },
  };
}
