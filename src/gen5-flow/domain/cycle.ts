/**
 * 段階の切り替わりと周回の判定 (純関数、 spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-02)。
 *
 * 段階 (`cc:gen5-stage`) と周回 (`cc:gen5-cycle`) は変更列に積む記録そのもので、 別表を持たない。
 * 前の段階と周回番号は、 最後に積んだ記録の summary から読む。 その書式と読み方をここで 1 か所に持つ。
 */
import type { Gen5StepId } from "./steps.js";

export interface Gen5TransitionInput {
  /** 最後に積んだ `cc:gen5-stage` の後のステップ。 まだ無ければ null。 */
  previousStep: Gen5StepId | null;
  /** 最後に積んだ `cc:gen5-cycle` の番号。 まだ無ければ null。 */
  currentCycle: number | null;
  /** 今回のシグナルのステップ。 */
  nextStep: Gen5StepId;
}

export interface Gen5Transition {
  /** 積む段階の記録。 前と同じステップなら null。 */
  stage: { from: Gen5StepId | null; to: Gen5StepId } | null;
  /** 積む周回の番号。 周回が始まらなければ null。 */
  cycle: number | null;
}

/** 周回の始まりとみなす前のステップ (7 以上、 つまり審査中かマージ後から 1 へ戻った)。 */
const CYCLE_RESTART_FROM: Gen5StepId = 7;

/**
 * CC-GEN5-DRIVE-02:
 * - 前と違うステップなら段階の記録を積む。
 * - 次が 1 で、 まだ周回が無い (初回) か前が 7 以上なら周回を +1 する (初回は 1)。
 */
export function decideGen5Transition(input: Gen5TransitionInput): Gen5Transition {
  if (input.previousStep === input.nextStep) return { stage: null, cycle: null };
  const stage = { from: input.previousStep, to: input.nextStep };
  const restarts = input.nextStep === 1
    && (input.currentCycle === null || (input.previousStep !== null && input.previousStep >= CYCLE_RESTART_FROM));
  return { stage, cycle: restarts ? (input.currentCycle ?? 0) + 1 : null };
}

const NONE = "なし";

/** 段階の記録の summary: `<前>→<後>` (前が無ければ `なし`)。 */
export function gen5StageSummary(from: Gen5StepId | null, to: Gen5StepId): string {
  return `${from ?? NONE}→${to}`;
}

/** 段階の記録の summary から後のステップを読む。 読めなければ null。 */
export function parseGen5StageSummary(summary: string): Gen5StepId | null {
  const match = /→([1-8])$/.exec(summary.trim());
  return match ? (Number(match[1]) as Gen5StepId) : null;
}

/** 周回の記録の summary: `周回 <n> を開始 (<前>→1)`。 */
export function gen5CycleSummary(number: number, from: Gen5StepId | null): string {
  return `周回 ${number} を開始 (${gen5StageSummary(from, 1)})`;
}

/** 周回の記録の summary から番号を読む。 読めなければ null。 */
export function parseGen5CycleSummary(summary: string): number | null {
  const match = /^周回 (\d+) /.exec(summary);
  if (!match) return null;
  const number = Number(match[1]);
  return Number.isSafeInteger(number) && number > 0 ? number : null;
}
