/**
 * 巡回 (1 分) から呼ぶカード同期の use case。出所を読み、無ければ作り、解決したら閉じる。
 * 持ち主のセッションが active でない判断カードは破棄する (実装メモ 14)。
 * 判定は card-sync-policy.ts / card-discard-policy.ts。カードの開閉は受け手 (依頼窓口のスレッド) へ知らせる (破棄は知らせない)。
 *
 * @implements spec/feature/control-cards.md — 同期 (CC-V5-INV-03) / 破棄 (CC-V5-INV-08)
 */
import type { ControlCard } from "./card-domain.js";
import { planCardDiscards, type CardDiscardPlan, type CardOwnership } from "./card-discard-policy.js";
import { planCardSync, type CardSyncPlan } from "./card-sync-policy.js";
import type { ControlCardsRepository } from "./repository.js";
import type { CardSources } from "./sources.js";
import type { Awaitable } from "../shared/awaitable.js";

export type CardChange = { kind: "opened" | "closed"; card: ControlCard };

export interface CardSyncPorts {
  repo: ControlCardsRepository;
  sources: Pick<CardSources, "read">;
  /** セッションが終わっているか。不明は null。巡回の初めに開いているカードのセッションの分だけ引く。 */
  sessionEnded: (sessionId: string) => Awaitable<boolean | null>;
  /** 持ち主の判定材料 (card-owner-sessions.ts)。throw したらその巡回は何も捨てない。無ければ破棄しない。 */
  ownership?: () => Awaitable<CardOwnership>;
  now: () => number;
  id: () => string;
  onChange?: (change: CardChange) => void;
  log: { warn(message: string): void };
}

export type CardSyncResult = CardSyncPlan & { discard: CardDiscardPlan };

const identity = (kind: string, key: string) => `${kind}\u0000${key}`;

async function readOwnership(ports: CardSyncPorts): Promise<CardOwnership | null> {
  if (!ports.ownership) return null;
  try {
    return await ports.ownership();
  } catch (error) {
    ports.log.warn(`control card ownership unreadable; nothing discarded this round: ${String(error)}`);
    return null;
  }
}

export async function syncControlCards(ports: CardSyncPorts): Promise<CardSyncResult> {
  const readings = await ports.sources.read();
  const openCards = await ports.repo.listOpen();
  // 判定 (planCardSync) は同期なので、開いているカードのセッションの終わりを先に引いておく。
  const ended = new Map<string, boolean | null>();
  for (const card of openCards) {
    if (card.session_id && !ended.has(card.session_id)) ended.set(card.session_id, await ports.sessionEnded(card.session_id));
  }
  const synced = planCardSync({ readings, openCards, sessionEnded: (sessionId) => ended.get(sessionId) ?? null });
  for (const kind of synced.unreadable) ports.log.warn(`control card source unreadable: ${kind}; its cards stay open`);
  // 破棄したカードは出所がまだ開いていても作り直さない (CC-V5-INV-08)。
  const discarded = new Set((await ports.repo.discardedSources()).map((row) => identity(row.source_kind, row.source_key)));
  const plan: CardSyncPlan = { ...synced, create: synced.create.filter((item) => !discarded.has(identity(item.source_kind, item.source_key))) };
  const discard = planCardDiscards({
    openCards, create: plan.create, closing: new Set(plan.close.map((row) => row.id)), ownership: await readOwnership(ports),
  });
  const now = ports.now();
  const changes: CardChange[] = [];
  await ports.repo.transaction(async (repo) => {
    for (const item of discard.createOpen) {
      const card = await repo.open(ports.id(), item, now);
      if (card.state === "open") changes.push({ kind: "opened", card });
    }
    for (const { item, reason } of discard.createDiscarded) await repo.openDiscarded(ports.id(), item, reason, now);
    for (const row of plan.refresh) await repo.refresh(row.id, row, now);
    for (const row of plan.close) {
      if (await repo.close(row.id, row.reason, now)) changes.push({ kind: "closed", card: (await repo.find(row.id))! });
    }
    for (const row of discard.discard) await repo.discard(row.id, row.reason, now);
  });
  for (const change of changes) notify(ports, change);
  return { ...plan, discard };
}

export function notify(ports: Pick<CardSyncPorts, "onChange" | "log">, change: CardChange): void {
  try { ports.onChange?.(change); } catch (error) { ports.log.warn(`control card notice failed: ${String(error)}`); }
}
