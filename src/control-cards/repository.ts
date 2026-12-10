/**
 * control_cards / control_card_reminders の保存 (adapter)。
 *
 * @implements spec/feature/control-cards.md — 状態の所有者 control_cards
 */
import type { DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import { argsOf } from "../db/port/named-args.js";
import { inWriteTransaction } from "../db/port/write-transaction.js";
import {
  CARD_KIND_OF,
  DEFAULT_REMIND_AFTER_MS,
  type CardDiscardReason,
  type CardSourceItem,
  type CardState,
  type CardTriagePatch,
  type ControlCard,
} from "./card-domain.js";

export interface ReminderRecord {
  id: number;
  card_id: string;
  sent_at: number;
  channel: string;
  text: string;
}

export class ControlCardsRepository {
  constructor(private readonly db: DbQueryable) {}

  /** 書き込みのトランザクション 1 つで行う。 fn の中ではここで渡す repo だけを使い、 DB 以外のものを待たない。 */
  transaction<T>(fn: (repo: ControlCardsRepository) => Promise<T>): Promise<T> {
    return inWriteTransaction(this.db, (tx) => fn(new ControlCardsRepository(tx)));
  }

  async find(id: string): Promise<ControlCard | null> {
    return (await queryOne<ControlCard>(this.db, "SELECT * FROM control_cards WHERE id = ?", [id])) ?? null;
  }

  async findBySource(kind: string, key: string): Promise<ControlCard | null> {
    return (await queryOne<ControlCard>(this.db, "SELECT * FROM control_cards WHERE source_kind = ? AND source_key = ?", [kind, key])) ?? null;
  }

  async listOpen(): Promise<ControlCard[]> {
    return await this.db.query<ControlCard>("SELECT * FROM control_cards WHERE state = 'open' ORDER BY raised_at ASC, id ASC");
  }

  /**
   * 一覧。state 省略で開閉とも (破棄は含めない)、閉じた・破棄したものは新しい順に limit 件まで。
   * 破棄したカードは state = discarded のときだけ返す (CC-V5-INV-08)。
   */
  async list(state: CardState | null, limit: number): Promise<ControlCard[]> {
    if (state === "open") return await this.listOpen();
    if (state === "closed") {
      return await this.db.query<ControlCard>("SELECT * FROM control_cards WHERE state = 'closed' ORDER BY closed_at DESC LIMIT ?", [limit]);
    }
    if (state === "discarded") {
      return await this.db.query<ControlCard>("SELECT * FROM control_cards WHERE state = 'discarded' ORDER BY discarded_at DESC, id ASC LIMIT ?", [limit]);
    }
    return [...await this.listOpen(), ...await this.list("closed", limit)];
  }

  /** 破棄したカードの出所 (同期で作り直さないため、1 回の照会で引く)。 */
  async discardedSources(): Promise<Array<{ source_kind: string; source_key: string }>> {
    return await this.db.query<{ source_kind: string; source_key: string }>("SELECT source_kind, source_key FROM control_cards WHERE state = 'discarded'");
  }

  async countDiscarded(): Promise<number> {
    return (await queryOne<{ n: number }>(this.db, "SELECT COUNT(*) AS n FROM control_cards WHERE state = 'discarded'"))?.n ?? 0;
  }

  /** セッション別のカード (依頼詳細)。破棄したものは出さない。 */
  async listBySession(sessionId: string): Promise<ControlCard[]> {
    return await this.db.query<ControlCard>("SELECT * FROM control_cards WHERE session_id = ? AND state != 'discarded' ORDER BY raised_at ASC", [sessionId]);
  }

  /**
   * 出所の 1 件からカードを作る。同じ出所のカードが閉じていれば開き直す (出所が再び未解決になった)。
   * 破棄したカードは開き直さない (CC-V5-INV-08)。既定の捌き: 優先度 normal、催促は 24 時間後 (§3)。
   */
  async open(id: string, item: CardSourceItem, now: number): Promise<ControlCard> {
    const existing = await this.findBySource(item.source_kind, item.source_key);
    if (existing) {
      if (existing.state === "open" || existing.state === "discarded") return existing;
      await this.db.exec(`UPDATE control_cards SET state = 'open', summary = ?, link = ?, closed_at = NULL, close_reason = NULL,
        human_action = COALESCE(?, human_action), remind_at = ?, updated_at = ? WHERE id = ?`, [item.summary, item.link, item.human_action ?? null, now + DEFAULT_REMIND_AFTER_MS, now, existing.id]);
      return (await this.find(existing.id))!;
    }
    await this.db.exec(`INSERT INTO control_cards (id, source_kind, source_key, card_kind, summary, human_action, session_id, project, link, state,
        raised_at, priority, remind_at, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'open',
        ?, 'normal', ?, ?, ?)`, argsOf({
      id, ...item, human_action: item.human_action ?? null, card_kind: CARD_KIND_OF[item.source_kind], remind_at: now + DEFAULT_REMIND_AFTER_MS, now,
    }, "id", "source_kind", "source_key", "card_kind", "summary", "human_action", "session_id", "project", "link", "raised_at", "remind_at", "now", "now"));
    return (await this.find(id))!;
  }

  /**
   * 持ち主が active でない出所を最初から破棄済みで残す (毎巡回作り直さないため)。閉じていたカードは破棄に移す。
   * 開いている・破棄済みのカードは変えない。
   */
  async openDiscarded(id: string, item: CardSourceItem, reason: CardDiscardReason, now: number): Promise<ControlCard> {
    const existing = await this.findBySource(item.source_kind, item.source_key);
    if (existing) {
      if (existing.state === "closed") {
        await this.db.exec(`UPDATE control_cards SET state = 'discarded', discarded_at = ?, discard_reason = ?, remind_at = NULL, updated_at = ?
          WHERE id = ? AND state = 'closed'`, [now, reason, now, existing.id]);
        return (await this.find(existing.id))!;
      }
      return existing;
    }
    await this.db.exec(`INSERT INTO control_cards (id, source_kind, source_key, card_kind, summary, human_action, session_id, project, link, state,
        raised_at, discarded_at, discard_reason, priority, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'discarded',
        ?, ?, ?, 'normal', ?, ?)`, argsOf({
      id, ...item, human_action: item.human_action ?? null, card_kind: CARD_KIND_OF[item.source_kind], reason, now,
    }, "id", "source_kind", "source_key", "card_kind", "summary", "human_action", "session_id", "project", "link", "raised_at", "now", "reason", "now", "now"));
    return (await this.find(id))!;
  }

  /** 開いているときだけ破棄する。出所は書き換えない (CC-V5-INV-02)。破棄したら true。 */
  async discard(id: string, reason: CardDiscardReason, now: number): Promise<boolean> {
    return (await this.db.exec(`UPDATE control_cards SET state = 'discarded', discarded_at = ?, discard_reason = ?, remind_at = NULL, updated_at = ?
      WHERE id = ? AND state = 'open'`, [now, reason, now, id])).changes === 1;
  }

  async refresh(id: string, item: Pick<CardSourceItem, "summary" | "link" | "human_action">, now: number): Promise<void> {
    await this.db.exec(`UPDATE control_cards SET summary = ?, link = ?, human_action = COALESCE(?, human_action), updated_at = ?
      WHERE id = ? AND state = 'open'`, [item.summary, item.link, item.human_action ?? null, now, id]);
  }

  /** 開いているときだけ閉じる。閉じたら true。 */
  async close(id: string, reason: string, now: number): Promise<boolean> {
    return (await this.db.exec("UPDATE control_cards SET state = 'closed', closed_at = ?, close_reason = ?, updated_at = ? WHERE id = ? AND state = 'open'", [now, reason, now, id])).changes === 1;
  }

  /** 捌きの列だけを書く (CC-V5-INV-04)。開いているカードにだけ効く。 */
  async triage(id: string, patch: CardTriagePatch, triagedBy: string, now: number): Promise<ControlCard | null> {
    const current = await this.find(id);
    if (!current || current.state !== "open") return null;
    const next = { ...current, ...patch };
    await this.db.exec(`UPDATE control_cards SET priority = ?, assignee = ?, remind_at = ?,
        reminder_text = ?, card_group = ?, human_action = COALESCE(NULLIF(human_action, ''), ?),
        triaged_by = ?, triaged_at = ?, updated_at = ?
      WHERE id = ? AND state = 'open'`, argsOf({
      id, priority: next.priority, assignee: next.assignee, remind_at: next.remind_at, reminder_text: next.reminder_text,
      card_group: next.card_group, human_action: patch.human_action ?? null, triaged_by: triagedBy, now,
    }, "priority", "assignee", "remind_at", "reminder_text", "card_group", "human_action", "triaged_by", "now", "now", "id"));
    return await this.find(id);
  }

  /** 催促の予定だけを動かす (催促の送信後)。捌きの出所は変えない。 */
  async reschedule(id: string, remindAt: number, now: number): Promise<void> {
    await this.db.exec("UPDATE control_cards SET remind_at = ?, updated_at = ? WHERE id = ? AND state = 'open'", [remindAt, now, id]);
  }

  async lastReminderAt(cardId: string): Promise<number | null> {
    const row = await queryOne<{ at: number | null }>(this.db, "SELECT MAX(sent_at) AS at FROM control_card_reminders WHERE card_id = ?", [cardId]);
    return row?.at ?? null;
  }

  async recordReminder(cardId: string, sentAt: number, channel: string, text: string): Promise<void> {
    await this.db.exec("INSERT INTO control_card_reminders (card_id, sent_at, channel, text) VALUES (?, ?, ?, ?)", [cardId, sentAt, channel, text]);
  }

  async reminders(cardId: string, limit = 20): Promise<ReminderRecord[]> {
    return await this.db.query<ReminderRecord>("SELECT * FROM control_card_reminders WHERE card_id = ? ORDER BY sent_at DESC LIMIT ?", [cardId, limit]);
  }
}
