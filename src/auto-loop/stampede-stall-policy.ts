import { contract } from './ontime-runtime.js'; /* augur-inject:import:8564a4a2 */
import augurContract_bbd24e3d from './stampede-stall.contract.js'; /* augur-inject:contract-predicate:31de2ab7 */
export const STAMPEDE_STALL_MS = 30 * 60 * 1000;

export interface StallBlocker {
  key: string;
  reason: "確認待ち" | "コマンド実行";
  since: number;
}

export function stalledReason(now: number, progressAt: number, blocker: StallBlocker | null): StallBlocker["reason"] | null {
  if (!blocker || !Number.isFinite(progressAt) || !Number.isFinite(blocker.since)) return null;
  return now - Math.max(progressAt, blocker.since) >= STAMPEDE_STALL_MS ? blocker.reason : null;
}
// @ts-expect-error augur-inject
stalledReason = contract(stalledReason, { ...augurContract_bbd24e3d, contractId: 'stampede-C-902', mode: 'observe', sample: 1, where: 'src/auto-loop/stampede-stall-policy.ts:9', rule: 'contract-wrap', id: 'bbd24e3d' }); /* augur-inject:contract-wrap:bbd24e3d */
