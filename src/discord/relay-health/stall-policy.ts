/**
 * 配達の停止判定 (純関数)。 spec/feature/discord-relay-health.md §2。
 *
 * 入力は DB の保存済みの発言と配達記録だけ。 プロセス内の集計には依存しない (再起動で判定が変わらない)。
 *
 * @implements CC-RLYH-02
 * @implements CC-RLYH-03
 * @implements CC-RLYH-04
 */

/** 未配達をすぐ停止と呼ばない猶予。 配達は webhook の直列送信 (0.5 秒間隔) を待つことがある。 */
export const RELAY_STALL_GRACE_SEC = 180;
/** 数える発言の古さの上限。 これより古い未配達は、 いま起きている停止とは見ない。 */
export const RELAY_STALL_WINDOW_SEC = 6 * 60 * 60;

export type RelayStallState = "ok" | "pending" | "stalled";

/** 配達を期待する発言 (最終回答で中継してよいもの) と、 その配達記録。 */
export interface ExpectedRelayMessage {
  id: number;
  ts: number;
  /** Discord への配達記録の時刻。 無ければ null。 */
  deliveredTs: number | null;
}

export interface RelayStallInput {
  nowSec: number;
  /** 期待する発言 (新しい順でも古い順でもよい)。 */
  expected: readonly ExpectedRelayMessage[];
  /** このセッションで最後に Discord へ配達された発言の時刻 (種類を問わない)。 */
  lastDeliveredTs: number | null;
  graceSec?: number;
  windowSec?: number;
}

export interface RelayStallJudgement {
  state: RelayStallState;
  /** 未配達の件数 (窓の内側)。 後続が届いて取りこぼしになったものも数える。 */
  undelivered: number;
  oldestUndeliveredId: number | null;
  oldestUndeliveredTs: number | null;
  /** 後続が届いたので停止とは見ない取りこぼしの件数。 */
  skippedBeforeDelivery: number;
}

export function judgeRelayStall(input: RelayStallInput): RelayStallJudgement {
  const grace = input.graceSec ?? RELAY_STALL_GRACE_SEC;
  const window = input.windowSec ?? RELAY_STALL_WINDOW_SEC;
  const undelivered = input.expected
    .filter((m) => m.deliveredTs === null && input.nowSec - m.ts <= window)
    .sort((a, b) => a.ts - b.ts || a.id - b.id);
  if (undelivered.length === 0) {
    return { state: "ok", undelivered: 0, oldestUndeliveredId: null, oldestUndeliveredTs: null, skippedBeforeDelivery: 0 };
  }
  const lastDelivered = input.lastDeliveredTs;
  // 未配達より後に何かが届いているなら、 配達の口は生きている。 その前の取りこぼしは停止ではない。
  const stillBlocked = undelivered.filter((m) => lastDelivered === null || lastDelivered < m.ts);
  const skipped = undelivered.length - stillBlocked.length;
  const oldest = stillBlocked[0];
  if (!oldest) {
    return {
      state: "ok",
      undelivered: undelivered.length,
      oldestUndeliveredId: undelivered[0]!.id,
      oldestUndeliveredTs: undelivered[0]!.ts,
      skippedBeforeDelivery: skipped,
    };
  }
  const state: RelayStallState = input.nowSec - oldest.ts > grace ? "stalled" : "pending";
  return {
    state,
    undelivered: stillBlocked.length,
    oldestUndeliveredId: oldest.id,
    oldestUndeliveredTs: oldest.ts,
    skippedBeforeDelivery: skipped,
  };
}
