import { autoLoopBusinessDate } from "./policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:5fdbc1df */
import augurContract_5be75091 from './regression-schedule.contract.js'; /* augur-inject:contract-predicate:efacc30e */
import augurContract_e195e2a9 from './regression-create.contract.js'; /* augur-inject:contract-predicate:60c68867 */

export const DEFAULT_REGRESSION_DAYS = 7;
export const DEFAULT_REGRESSION_RUNS = 7;
const DAY_MS = 86_400_000;

export type RegressionResult = "passed" | "failed" | "unknown";

export interface RegressionSchedule {
  expiresOn: string;
  lastDay: string | null;
  lastResult: RegressionResult | null;
  runs: number;
  maxRuns: number;
}

export function regressionAction(state: RegressionSchedule, day: string): "run" | "remove" | "hold" | "wait" {
  if (day >= state.expiresOn || state.runs >= state.maxRuns) return state.lastResult === "passed" ? "remove" : "hold";
  return state.lastDay === day ? "wait" : "run";
}
// @ts-expect-error augur-inject
regressionAction = contract(regressionAction, { ...augurContract_5be75091, contractId: 'auto-loop-regression-C-637', mode: 'observe', sample: 1, where: 'src/auto-loop/regression-policy.ts:17', rule: 'contract-wrap', id: '5be75091' }); /* augur-inject:contract-wrap:5be75091 */
export function isRegressionMerge(merge: { status: string; mergedAt: number; regressionJob: boolean }, day: string): boolean {
  return merge.status === "merged" && !merge.regressionJob && Number.isFinite(merge.mergedAt)
    && autoLoopBusinessDate(merge.mergedAt) === day;
}
// @ts-expect-error augur-inject
isRegressionMerge = contract(isRegressionMerge, { ...augurContract_e195e2a9, contractId: 'auto-loop-regression-C-638', mode: 'observe', sample: 1, where: 'src/auto-loop/regression-policy.ts:21', rule: 'contract-wrap', id: 'e195e2a9' }); /* augur-inject:contract-wrap:e195e2a9 */

export function regressionDayStart(day: string): number {
  return Date.parse(`${day}T04:00:00+09:00`);
}

export function addRegressionDays(day: string, count: number): string {
  return autoLoopBusinessDate(regressionDayStart(day) + count * DAY_MS);
}

export function regressionLifetime(mergedAt: number, days = DEFAULT_REGRESSION_DAYS): { createdOn: string; expiresOn: string } {
  const createdOn = autoLoopBusinessDate(mergedAt);
  return {
    createdOn,
    expiresOn: addRegressionDays(createdOn, days),
  };
}
