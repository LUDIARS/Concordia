/**
 * 相談 API の利用者ごと・セッションごとの上限の判定と、 履歴の長さの切り詰め (純関数)。
 *
 * - 依頼者ごとに 1 日 (UTC 0 時から) の回数と費用、 セッションごとに回数と費用の上限を持つ。 上限に達したら API を呼ばない。
 * - 費用を計上できない (単価の無いモデルの) ターンが同じ期間にあれば、 費用の上限を判定できないので呼ばない。
 * - 履歴は推定トークン数の上限を超えたら古い発言から落とす (最新の相談者の発言は必ず残す)。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §8
 */
import type { ConsultTurn } from "./consult-api-types.js";

export interface ConsultApiLimits {
  dailyTurns: number;
  dailyUsd: number;
  sessionTurns: number;
  sessionUsd: number;
  historyMaxTokens: number;
}

export const CONSULT_API_DEFAULT_LIMITS: ConsultApiLimits = {
  dailyTurns: 50,
  dailyUsd: 5,
  sessionTurns: 30,
  sessionUsd: 3,
  historyMaxTokens: 60_000,
};

export interface ConsultUsageWindow {
  turns: number;
  usd: number;
  /** 費用を計上できなかったターンの数。 */
  unpriced: number;
}

export type ConsultLimitVerdict =
  | { ok: true }
  | { ok: false; reason: "daily_turns" | "daily_usd" | "session_turns" | "session_usd" | "uncountable" };

export function consultTurnAllowed(input: {
  limits: ConsultApiLimits;
  daily: ConsultUsageWindow;
  session: ConsultUsageWindow;
}): ConsultLimitVerdict {
  const { limits, daily, session } = input;
  if (daily.unpriced > 0 || session.unpriced > 0) return { ok: false, reason: "uncountable" };
  if (daily.turns >= limits.dailyTurns) return { ok: false, reason: "daily_turns" };
  if (daily.usd >= limits.dailyUsd) return { ok: false, reason: "daily_usd" };
  if (session.turns >= limits.sessionTurns) return { ok: false, reason: "session_turns" };
  if (session.usd >= limits.sessionUsd) return { ok: false, reason: "session_usd" };
  return { ok: true };
}

/** UTC のその日の 0 時 (ミリ秒)。 */
export function startOfUtcDayMs(nowMs: number): number {
  return Math.floor(nowMs / 86_400_000) * 86_400_000;
}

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
