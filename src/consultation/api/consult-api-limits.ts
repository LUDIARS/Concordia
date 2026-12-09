/**
 * 相談 API の履歴の長さの切り詰め (純関数)。
 *
 * - 履歴は推定トークン数の上限を超えたら古い発言から落とす (最新の相談者の発言は必ず残す)。
 * - 回数・費用の上限は組織キー予算 (spec org-key-budget、 consult-api-meter.ts・consult-api-budget.ts) が持つ。
 *   依頼者ごと・セッションごとの env の上限 (B4 より前の仕組み) は使わない。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §8
 */
import type { ConsultTurn } from "./consult-api-types.js";

/** 履歴の推定トークン数の上限の既定値。 */
export const CONSULT_API_DEFAULT_HISTORY_MAX_TOKENS = 60_000;

/** 推定トークン数 (多めに見積もる: ASCII 4 文字で 1、 それ以外は 1 文字で 1)。 */
export function estimateTokens(text: string): number {
  let ascii = 0;
  let other = 0;
  for (const ch of text) {
    if (ch.charCodeAt(0) < 0x80) ascii += 1;
    else other += 1;
  }
  return Math.ceil(ascii / 4) + other;
}

/**
 * 履歴を上限まで古い方から落とす。 先頭は相談者の発言にそろえる (API の決まり)。
 * 落としたときは dropped に落とした発言の数を返す。
 */
export function trimConsultHistory(turns: readonly ConsultTurn[], maxTokens: number): { turns: ConsultTurn[]; dropped: number } {
  const kept: ConsultTurn[] = [];
  let total = 0;
  for (let i = turns.length - 1; i >= 0; i -= 1) {
    const turn = turns[i]!;
    const cost = estimateTokens(turn.text);
    if (kept.length > 0 && total + cost > maxTokens) break;
    kept.unshift(turn);
    total += cost;
  }
  while (kept.length > 1 && kept[0]!.role !== "user") kept.shift();
  return { turns: kept, dropped: turns.length - kept.length };
}
