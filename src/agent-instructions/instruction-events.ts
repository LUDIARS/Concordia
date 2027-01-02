/**
 * 指令の出来事 (登録・受領・回答・再配信・補足) を、 後から差し込む受け手 (Discord の「muse-指令」チャンネル) へ流す
 * (spec/feature/agent-instructions-bridge.md CC-INST-INV-08 / INV-12)。
 *
 * 受け手は後追い・best-effort。 受け手が throw / reject しても、 指令の登録・ack・result は失敗させない (warn ログだけ)。
 * 受け手が未接続 (Bot 未起動・子会社 Bot) の間に起きた出来事は、 上限付きで溜めて (スプール)、
 * 次に attach されたときに起きた順に流す。 配達に失敗した出来事も 1 回だけスプールへ戻し、
 * 次の attach で再送する (それでも失敗したら warn だけ残して捨てる。二重投稿の可能性より
 * 「回答が届かない」方を避けるが、無限再送はしない)。
 * スプールはプロセス内だけ (Cc 再起動では消える)。指令そのものの正本は DB の行であり、
 * 出来事は表示用なので、再起動を跨ぐ永続化はしない (CC-INST-INV-12)。
 *
 * @implements spec/feature/agent-instructions-bridge.md — 指令の出来事
 */

import type { FinalStatus } from "./instruction-policy.js";

export type InstructionEvent =
  | { kind: "registered"; id: string; agent: string; type: string; title: string; body: string; createdAt: string }
  | { kind: "acked"; id: string; agent: string; title: string; ackedAt: string }
  | { kind: "finished"; id: string; agent: string; title: string; status: FinalStatus; summary: string; detail: string | null; finishedAt: string }
  | { kind: "requeued"; id: string; agent: string; title: string }
  /** 後追いの補足 (Muse の試遊結果の中継の状態など)。 登録の投稿への返信にする。 */
  | { kind: "note"; id: string; agent: string; text: string };

/** 受け手。 Promise を返してよい (待たない)。 */
export type InstructionEventListener = (event: InstructionEvent) => void | Promise<void>;

/** 未接続中に溜める出来事の上限。超えたら古いものから捨て、捨てた件数を warn に残す。 */
export const INSTRUCTION_EVENT_SPOOL_LIMIT = 500;

export interface InstructionEventRelay {
  emit(event: InstructionEvent): void;
  /** 受け手を差し替える。 null で外す。差し込んだとき、溜まっていた出来事を順に流す。 */
  attach(listener: InstructionEventListener | null): void;
  /**
   * attach とは別の受け手を足す (管制カードの dots の回答、spec/feature/control-cards.md)。返り値で外す。
   * attach の受け手 (「muse-指令」チャンネル) は変えない。失敗の扱いは attach と同じ。
   * subscribe 側はスプールの対象にしない (管制カードは DB の現在状態から描き直せるため)。
   */
  subscribe(listener: InstructionEventListener): () => void;
  /** 溜まっている出来事の件数 (観測・テスト用)。 */
  spooledCount(): number;
}

interface SpooledEvent {
  event: InstructionEvent;
  /** 配達を試みて失敗した回数。1 回失敗したら次の attach で最後の再送をする。 */
  failures: number;
}

export function createInstructionEventRelay(
  log: { warn(detail: Record<string, unknown>, message: string): void },
  options: { spoolLimit?: number } = {},
): InstructionEventRelay {
  const spoolLimit = options.spoolLimit ?? INSTRUCTION_EVENT_SPOOL_LIMIT;
  let listener: InstructionEventListener | null = null;
  const subscribers = new Set<InstructionEventListener>();
  const spool: SpooledEvent[] = [];
  let dropped = 0;
  const warn = (event: InstructionEvent, error: unknown) => log.warn(
    { id: event.id, kind: event.kind, error: error instanceof Error ? error.message : String(error) },
    "agent instruction event could not be delivered",
  );
  const enqueue = (entry: SpooledEvent) => {
    spool.push(entry);
    while (spool.length > spoolLimit) {
      spool.shift();
      dropped += 1;
    }
    if (dropped > 0 && spool.length === spoolLimit) {
      log.warn({ dropped, spoolLimit }, "agent instruction event spool overflowed; oldest events dropped");
      dropped = 0;
    }
  };
  const deliverAttached = (target: InstructionEventListener, entry: SpooledEvent) => {
    const fail = (error: unknown) => {
      warn(entry.event, error);
      // 1 回目の失敗だけスプールへ戻す。受け手が外れていれば次の attach で再送される。
      // 受け手が付いたままなら、次に attach し直されるまで溜まる (無限再送を避ける)。
      if (entry.failures < 1) enqueue({ event: entry.event, failures: entry.failures + 1 });
    };
    try {
      const pending = target(entry.event);
      if (pending && typeof pending.then === "function") pending.then(undefined, fail);
    } catch (error) {
      fail(error);
    }
  };
  const deliverSubscriber = (target: InstructionEventListener, event: InstructionEvent) => {
    try {
      const pending = target(event);
      if (pending && typeof pending.then === "function") pending.then(undefined, (error: unknown) => warn(event, error));
    } catch (error) {
      warn(event, error);
    }
  };
  return {
    emit(event) {
      if (listener) deliverAttached(listener, { event, failures: 0 });
      else enqueue({ event, failures: 0 });
      for (const subscriber of [...subscribers]) deliverSubscriber(subscriber, event);
    },
    attach(next) {
      listener = next;
      if (!next) return;
      const queued = spool.splice(0, spool.length);
      for (const entry of queued) deliverAttached(next, entry);
    },
    subscribe(next) {
      subscribers.add(next);
      return () => { subscribers.delete(next); };
    },
    spooledCount: () => spool.length,
  };
}
