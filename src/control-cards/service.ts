/**
 * 管制カードの読み取りと人間の捌きの use case (Web と Discord が同じものを呼ぶ、CC-V5-INV-07)。
 * 人間が変えられるのも捌きの列だけ。カードを閉じられるのは人間依頼の「済み」だけ (CC-V5-INV-02)。
 *
 * @implements spec/feature/control-cards.md — 人間の捌き
 */
import { randomUUID } from "node:crypto";
import { CARD_SUMMARY_MAX_CHARS, clipText, type CardState, type CardTriagePatch, type ControlCard } from "./card-domain.js";
import type { HumanCommandCards } from "./human-command-cards.js";
import { humanCommandSourceKey } from "./human-command-cards.js";
import type { ControlCardsRepository, ReminderRecord } from "./repository.js";
import type { Awaitable } from "../shared/awaitable.js";

export type HumanCardUpdate =
  | { kind: "updated"; card: ControlCard }
  | { kind: "not_found" }
  | { kind: "closed" }
  | { kind: "not_owned" };

export class ControlCardsService {
  constructor(
    private readonly repo: ControlCardsRepository,
    private readonly humanCommands: HumanCommandCards,
    private readonly now: () => number,
    private readonly hasLaunchProposal?: (sourceKey: string) => Awaitable<boolean>,
  ) {}

  async list(state: CardState | null, limit = 100): Promise<ControlCard[]> {
    return await this.repo.list(state, Math.max(1, Math.min(limit, 500)));
  }

  /** 破棄したカードの件数 (画面の「破棄済み n 件」)。 */
  async discardedCount(): Promise<number> {
    return await this.repo.countDiscarded();
  }

  async find(id: string): Promise<ControlCard | null> {
    return await this.repo.find(id);
  }

  async bySession(sessionId: string): Promise<ControlCard[]> {
    return await this.repo.listBySession(sessionId);
  }

  async byDeskRequest(requestId: string): Promise<ControlCard[]> {
    const key = `desk:${requestId}`;
    const sources = ["desk-project-selection", "desk-routing-issue"];
    const cards: ControlCard[] = [];
    for (const source of sources) {
      const card = await this.repo.findBySource(source, key);
      if (card) cards.push(card);
    }
    return cards;
  }

  async reminders(id: string): Promise<ReminderRecord[]> {
    return await this.repo.reminders(id);
  }

  openKaizenJudgment(input: { key: string; project: string | null; summary: string }): Promise<ControlCard> {
    const now = this.now();
    return this.repo.transaction(async (repo) => (await repo.findBySource("kaizen-proposal", input.key)) ?? await repo.open(randomUUID(), {
      source_kind: "kaizen-proposal", source_key: input.key, project: input.project, session_id: null, link: null,
      summary: clipText(input.summary, CARD_SUMMARY_MAX_CHARS), raised_at: now,
    }, now));
  }

  /** 人間の捌き (5 列だけ)。 */
  async triage(id: string, patch: CardTriagePatch, actor: string): Promise<HumanCardUpdate> {
    const card = await this.repo.find(id);
    if (!card) return { kind: "not_found" };
    const updated = card.state === "open" ? await this.repo.triage(id, patch, `human:${clipText(actor, 100)}`, this.now()) : null;
    return updated ? { kind: "updated", card: updated } : { kind: "closed" };
  }

  /** カードが解決状態を持つ人間依頼・カイゼンの判断を済みにする (CC-V5-INV-02)。 */
  async markDone(id: string, actor: string): Promise<HumanCardUpdate> {
    const card = await this.repo.find(id);
    if (!card) return { kind: "not_found" };
    if (card.state !== "open") return { kind: "closed" };
    if (card.source_kind === "kaizen-proposal") {
      // 提案行 (launch_proposals) を持つカイゼンカードは実装カード側から解決する (CC-V5-INV-02)。
      // 提案行を持たない従来のカイゼンカードは今までどおり「済み」で閉じられる。
      if (this.hasLaunchProposal && await this.hasLaunchProposal(card.source_key)) {
        return { kind: "not_owned" };
      }
      const closed = await this.repo.close(id, `human:${clipText(actor, 100)}`, this.now()) ? await this.repo.find(id) : null;
      return closed ? { kind: "updated", card: closed } : { kind: "closed" };
    }
    if (card.source_kind !== "human-command") return { kind: "not_owned" };
    const closed = await this.humanCommands.markDone(card, actor);
    return closed ? { kind: "updated", card: closed } : { kind: "closed" };
  }

  /** Discord の人間依頼の OK ボタン (実装メモ 9「人間依頼の OK でカードも閉じる」)。 */
  async markHumanCommandDone(sessionMessageId: number, index: number, actor: string): Promise<ControlCard | null> {
    const card = await this.repo.findBySource("human-command", humanCommandSourceKey(sessionMessageId, index));
    return card ? await this.humanCommands.markDone(card, actor) : null;
  }
}
