/**
 * イベントバスのプロセスの外への配信 (spec/feature/kvs-signals.md の SPEC-CC-KVS-EVENT-RELAY)。
 *
 * - 出す側 (worker): バスの emit を KVS の pub/sub (`concordia:events`) へ出す。 出すのは棚卸し
 *   (event-relay-inventory.ts) で許可した種類と項目だけで、 ほかは今までどおりプロセスの中だけで回る。
 * - 受ける側 (本体): 受けたイベントのうち自分の印でないものを emitLocal で自分の購読側 (WS・Discord の Bot など) へ渡す。
 *   受けたイベントは中継へ戻さない。
 * - KVS が無い・落ちている: 出せなかったイベントは捨てる (今までどおり、 worker のイベントは本体へ届かない)。
 *   受けた側は今までどおり、 定期の読み直しで別のプロセスの書き込みを拾う。 emit は待たない・投げない。
 *
 * どのプロセスが出し、 どのプロセスが受けるかは credential-distribution.ts の表 (`eventRelay`) で決める。
 * chat-worker は本体の WS からイベントを受けるので、 出しも受けもしない (同じイベントが 2 本の道で届かないように)。
 *
 * SRP: バスと KVS をつなぐことだけ。
 */
import type { ConcordiaEvent } from "../events.js";
import type { ConcordiaKvs } from "./concordia-kvs.js";

/** バスのうち中継に使う所 (src/events.ts の EventBus)。 */
export interface RelayableBus {
  registerRelay(relay: (event: ConcordiaEvent) => void): () => void;
  emitLocal(event: ConcordiaEvent): void;
}

export type EventRelayMode = "publish" | "subscribe" | "none";

export interface EventRelayHandle {
  readonly mode: EventRelayMode;
  stop(): void;
}

/** 中継を始める。 KVS を使わないときは何もしない。 */
export async function startEventRelay(input: { kvs: ConcordiaKvs; bus: RelayableBus; mode: EventRelayMode }): Promise<EventRelayHandle> {
  const { kvs, bus, mode } = input;
  if (!kvs.enabled || mode === "none") return { mode: "none", stop: () => undefined };
  if (mode === "publish") {
    const unregister = bus.registerRelay((event) => {
      // 待たない。 KVS の失敗は concordia-kvs.ts が受けて投げない。
      void kvs.call("events:publish", (port) => port.publishEvent(event, kvs.origin), false);
    });
    return { mode, stop: unregister };
  }
  const unsubscribe = await kvs.call(
    "events:subscribe",
    (port) => port.subscribeEvents((event, origin) => {
      if (origin === kvs.origin) return;
      bus.emitLocal(event);
    }),
    () => undefined,
  );
  return { mode, stop: unsubscribe };
}
