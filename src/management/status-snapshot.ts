/**
 * 管制まとめ向けに、任務ごとの dots 連携状況を読む (読み取りだけ)。
 * 表示は control-session 側 (src/control-session/dots-status.ts) が決める。
 *
 * @implements spec/feature/control-session.md §11
 */
import { ACTIVE_STATES, type Decision, type ManagementRequest, type Mission, type RequestState } from "./domain.js";

/** 状況の読み取りに使う repository の口。 */
export interface StatusSnapshotRepo {
  listMissions(): Promise<Mission[]>;
  acknowledgedSeq(missionId: string): Promise<number>;
  pendingSeqs(projects: readonly string[], afterSeq: number, uptoSeq: number): Promise<number[]>;
  recentDecisions(missionId: string, limit: number): Promise<Decision[]>;
  listRequestsByStates(states: readonly RequestState[], limit: number): Promise<ManagementRequest[]>;
}

export interface MissionStatusSnapshot {
  name: string;
  status: Mission["status"];
  pendingChanges: number;
  lastDecisionAt: number | null;
  waitingHuman: number;
  launchFailed: number;
  running: number;
  reviewIntervalMinutes: number;
}

const COUNTED_STATES: readonly RequestState[] = ["waiting_human", "launch_failed", ...ACTIVE_STATES];
const REQUEST_SCAN_LIMIT = 1_000;

export async function readMissionStatusSnapshots(repo: StatusSnapshotRepo): Promise<MissionStatusSnapshot[]> {
  const requests = await repo.listRequestsByStates(COUNTED_STATES, REQUEST_SCAN_LIMIT);
  const snapshots: MissionStatusSnapshot[] = [];
  for (const mission of await repo.listMissions()) {
    const own = requests.filter((r) => r.mission_id === mission.id);
    const count = (states: readonly RequestState[]) => own.filter((r) => states.includes(r.state)).length;
    const acknowledged = await repo.acknowledgedSeq(mission.id);
    snapshots.push({
      name: mission.name,
      status: mission.status,
      pendingChanges: (await repo.pendingSeqs(mission.project_codes, acknowledged, Number.MAX_SAFE_INTEGER)).length,
      lastDecisionAt: (await repo.recentDecisions(mission.id, 1))[0]?.created_at ?? null,
      waitingHuman: count(["waiting_human"]),
      launchFailed: count(["launch_failed"]),
      running: count(ACTIVE_STATES),
      reviewIntervalMinutes: mission.review_interval_minutes,
    });
  }
  return snapshots;
}
