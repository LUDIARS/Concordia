/**
 * セッションごとの配達の状態を 1 つにまとめる (API・管理画面・通知が同じものを見る)。
 *
 * @implements CC-RLYH-02
 * @implements CC-RLYH-04
 */

import type { RelayDropCounts, RelayDropRecorder } from "./drop-recorder.js";
import { isFailureDrop } from "./drop-reasons.js";
import { judgeRelayStall, RELAY_STALL_GRACE_SEC, RELAY_STALL_WINDOW_SEC, type RelayStallJudgement } from "./stall-policy.js";
import type { RelayStallRepo } from "./stall-repo.js";
import type { Awaitable } from "../../shared/awaitable.js";

/** 停止なのに失敗の分類が 1 件も無いときの理由 (原因の断定ではない)。 */
export const UNKNOWN_NO_DROP_RECORD = "unknown_no_drop_record";

export interface RelaySessionHealth extends RelayStallJudgement {
  sessionId: string;
  channelId: string;
  lastDeliveredTs: number | null;
  /** プロセス内の集計 (失敗を先に)。 再起動で消える。 */
  drops: RelayDropCounts[];
  /** 停止のときの理由の見立て。 失敗の分類が無ければ `unknown_no_drop_record`。 */
  likelyReasons: string[];
}

export interface RelayHealthSnapshot {
  generatedAt: number;
  graceSec: number;
  windowSec: number;
  summary: { ok: number; pending: number; stalled: number };
  /** 停止を先に、 次に猶予内、 最後に正常。 */
  sessions: RelaySessionHealth[];
  /** プロセス全体の理由の集計。 */
  totals: RelayDropCounts[];
}

const STATE_ORDER = { stalled: 0, pending: 1, ok: 2 } as const;

export async function buildRelayHealthSnapshot(input: {
  repo: RelayStallRepo;
  drops: Pick<RelayDropRecorder, "forSession" | "totals">;
  nowSec: number;
  /** 指定があれば、 担当のセッションだけを見る。 */
  include?: (sessionId: string) => Awaitable<boolean>;
}): Promise<RelayHealthSnapshot> {
  const sessions: RelaySessionHealth[] = [];
  for (const bound of await input.repo.listBoundSessions()) {
    if (input.include && !await input.include(bound.sessionId)) continue;
    const lastDeliveredTs = await input.repo.lastDeliveredTs(bound.sessionId);
    const judgement = judgeRelayStall({
      nowSec: input.nowSec,
      expected: await input.repo.expectedMessages(bound.sessionId, input.nowSec - RELAY_STALL_WINDOW_SEC),
      lastDeliveredTs,
    });
    const drops = input.drops.forSession(bound.sessionId);
    const failures = drops.filter((entry) => isFailureDrop(entry.reason)).map((entry) => entry.reason as string);
    sessions.push({
      ...judgement,
      sessionId: bound.sessionId,
      channelId: bound.channelId,
      lastDeliveredTs,
      drops,
      likelyReasons: judgement.state === "stalled"
        ? (failures.length > 0 ? failures : [UNKNOWN_NO_DROP_RECORD])
        : [],
    });
  }
  sessions.sort((a, b) =>
    STATE_ORDER[a.state] - STATE_ORDER[b.state]
    || (a.oldestUndeliveredTs ?? Infinity) - (b.oldestUndeliveredTs ?? Infinity));
  const summary = { ok: 0, pending: 0, stalled: 0 };
  for (const session of sessions) summary[session.state] += 1;
  return {
    generatedAt: input.nowSec,
    graceSec: RELAY_STALL_GRACE_SEC,
    windowSec: RELAY_STALL_WINDOW_SEC,
    summary,
    sessions,
    totals: input.drops.totals(),
  };
}
