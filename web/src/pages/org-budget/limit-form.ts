/**
 * 上限の入力欄の状態 (文字のまま持つ) と、 保存する値への変換。 空欄は「上限なし」(null)。
 * 読めない値があれば、 その欄の名前を返して保存しない。
 */
import type { OkbLimit } from "../../lib/org-budget-api.js";
import { parseLimitValue } from "../../lib/org-budget-format.js";

export interface LimitText { usd: string; turns: string }

export const EMPTY_LIMIT: LimitText = { usd: "", turns: "" };

export function limitToText(limit: OkbLimit | null | undefined): LimitText {
  return { usd: limit?.usd == null ? "" : String(limit.usd), turns: limit?.turns == null ? "" : String(limit.turns) };
}

/** 文字の状態を上限にする。 読めない欄があれば `bad` にその名前を足す。 */
export function textToLimit(text: LimitText, label: string, bad: string[]): OkbLimit {
  const usd = parseLimitValue(text.usd, false);
  const turns = parseLimitValue(text.turns, true);
  if (usd === undefined) bad.push(`${label}の USD`);
  if (turns === undefined) bad.push(`${label}の回数`);
  return { usd: usd ?? null, turns: turns ?? null };
}

/** 回数・同時数の欄 (整数、 空欄は null)。 */
export function textToCount(text: string, label: string, bad: string[]): number | null {
  const value = parseLimitValue(text, true);
  if (value === undefined) bad.push(label);
  return value ?? null;
}

export const countToText = (value: number | null | undefined): string => (value == null ? "" : String(value));

export const isEmptyLimit = (text: LimitText): boolean => text.usd.trim() === "" && text.turns.trim() === "";
