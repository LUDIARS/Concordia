/**
 * 持ち主への知らせのしきい値 (純関数)。 会社・組織の段が上限の 80%・100% に達したら、 期間・段・しきい値ごとに 1 回だけ知らせる。
 * 文に金額・割合・人の名前を出さない (CC-OKB-INV-08)。 宛先は持ち主の DM (送るのは B6)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.4
 */

/** 今回の精算で新しく達したしきい値 (小さい順)。 上限が無い・0 なら無し。 */
export function reachedThresholds(input: {
  limitMicroUsd: number | null;
  afterMicroUsd: number;
  thresholds: readonly number[];
  alreadyNotified: readonly number[];
}): number[] {
  const { limitMicroUsd } = input;
  if (limitMicroUsd === null || limitMicroUsd <= 0) return [];
  const notified = new Set(input.alreadyNotified);
  return [...new Set(input.thresholds)]
    .filter((threshold) => threshold > 0 && !notified.has(threshold))
    .filter((threshold) => input.afterMicroUsd >= limitMicroUsd * threshold)
    .sort((a, b) => a - b);
}

/** 持ち主への知らせの文。 1 以上は「達しました」、 それ未満は「近づきました」。 */
export function ownerBudgetNoticeText(input: { scopeName: string; threshold: number }): string {
  const state = input.threshold >= 1 ? "達しました" : "近づきました";
  return `${input.scopeName}の相談の予算が上限に${state}。WebUI で確かめてください。`;
}
