/**
 * 見ている側が居なくなった Grok 委託を閉じる。
 *
 * Concordia が動いている途中で再起動すると、Grok の返事を受け取る相手がいなくなり、run が実行枠を塞いで残る。
 * 起こした側の上限 (GROK_RUN_LIMIT_MS) を過ぎても開いたままの run だけを `failed` にする。プロセスには触らない。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

import type { DelegationRepo, DelegationRunRow } from "../../db/delegation-repo.js";
import { isTendentiaGrokCallName } from "../../personal-contract/tendentia-grok.js";
import { startSupervisedInterval, type SupervisedIntervalHandle } from "../../shared/loop-bulkhead.js";
import { emitDelegationRunChanged } from "../run-events.js";
import { GROK_RUN_LIMIT_MS } from "./runner.js";
import { readStartedMarker } from "./started-marker.js";

export const LOST_GROK_RUN_MS = GROK_RUN_LIMIT_MS + 10 * 60_000;
export const LOST_GROK_RUN_ERROR = "grok_supervisor_lost";

export async function closeLostGrokRuns(
  repo: Pick<DelegationRepo, "listActiveRuns" | "updateRunStatus">,
  now = Date.now(),
  emitChanged: (run: DelegationRunRow) => void = (run) => { emitDelegationRunChanged(run); },
): Promise<number> {
  let closed = 0;
  for (const run of await repo.listActiveRuns()) {
    if (!isTendentiaGrokCallName(run.call_name) || run.status === "launching") continue;
    const started = await readStartedMarker(run.prompt_file_path) ?? run.created_at;
    if (now - started < LOST_GROK_RUN_MS) continue;
    const updated = await repo.updateRunStatus(run.id, "failed", LOST_GROK_RUN_ERROR);
    if (updated) { emitChanged(updated); closed++; }
  }
  return closed;
}

export function startLostGrokRunSweep(repo: Pick<DelegationRepo, "listActiveRuns" | "updateRunStatus">): SupervisedIntervalHandle {
  return startSupervisedInterval("tendentia-grok-lost-runs", () => closeLostGrokRuns(repo), { intervalMs: 5 * 60_000 });
}
