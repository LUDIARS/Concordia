import { dialectOf } from "../db/port/dialect.js";
import { createHash } from "node:crypto";
import { inWriteTransaction, queryOne } from "../db/port/db-port.js";
import { execStatements, lazySchema } from "../db/port/lazy-schema.js";
import type { DbQueryable } from "../db/port/types.js";
import { assertProjectionVersion, canonicalProjection, DialogueConflict, type Dialogue, type Projection,
  type HumanEvent, type EventRecord, type Acknowledgement, type Conversation, type DeliveryStatus, type PhaseNotice } from "./domain.js";

async function ensureSprintDialogueTables(db: DbQueryable): Promise<void> {
  await execStatements(db, [
    `CREATE TABLE IF NOT EXISTS sprint_dialogues (
      id TEXT PRIMARY KEY, dialogue_key TEXT NOT NULL UNIQUE, projection TEXT NOT NULL,
      delivery_status TEXT NOT NULL DEFAULT 'pending', last_error TEXT,
      thread_id TEXT, guild_id TEXT, thread_intent INTEGER NOT NULL DEFAULT 0,
      card_id TEXT, card_intent INTEGER NOT NULL DEFAULT 0, delivered_revision INTEGER NOT NULL DEFAULT 0,
      next_attempt_at INTEGER NOT NULL DEFAULT 0
    )`,
    `CREATE TABLE IF NOT EXISTS sprint_dialogue_events (
      id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, event TEXT NOT NULL, acknowledgement TEXT,
      delivered INTEGER NOT NULL DEFAULT 0, intent INTEGER NOT NULL DEFAULT 0
    )`,
    `CREATE TABLE IF NOT EXISTS sprint_dialogue_surfaces (
      guild_id TEXT PRIMARY KEY, forum_id TEXT, intent INTEGER NOT NULL DEFAULT 0, next_attempt_at INTEGER NOT NULL DEFAULT 0
    )`,
    `CREATE TABLE IF NOT EXISTS sprint_dialogue_conversations (
      id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, prompt TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'queued',
      output TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL, started_at INTEGER,
      delivered INTEGER NOT NULL DEFAULT 0, intent INTEGER NOT NULL DEFAULT 0
    )`,
    `CREATE TABLE IF NOT EXISTS sprint_dialogue_notices (
      id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, projection TEXT NOT NULL,
      delivered INTEGER NOT NULL DEFAULT 0, intent INTEGER NOT NULL DEFAULT 0
    )`,
    `CREATE TABLE IF NOT EXISTS sprint_dialogue_choices (
      id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, user_id TEXT NOT NULL, guild_id TEXT NOT NULL,
      thread_id TEXT NOT NULL, revision INTEGER NOT NULL, action TEXT NOT NULL, expires_at INTEGER NOT NULL,
      event_id TEXT
    )`,
  ]);
}

/** Cc-owned ledger. Intent is committed before every non-idempotent external effect. */
export class SprintDialoguesRepository {
  private readonly schema: () => Promise<void>;

  constructor(private readonly db: DbQueryable, schema?: () => Promise<void>) {
    this.schema = schema ?? lazySchema(db, ensureSprintDialogueTables);
  }

  /** 書き込みのトランザクション。 既にトランザクションの中ならその中で続ける。 */
  private async transaction<T>(run: (repo: SprintDialoguesRepository) => Promise<T>): Promise<T> {
    await this.schema();
    return inWriteTransaction(this.db, (tx) => run(tx === this.db ? this : new SprintDialoguesRepository(tx, this.schema)));
  }
  private decode(raw: unknown): Dialogue | null {
    if (!raw) return null;
    const r = raw as { id: string; projection: string; delivery_status: DeliveryStatus; last_error: string | null;
      thread_id: string | null; guild_id: string | null; thread_intent: number; card_id: string | null; card_intent: number; delivered_revision: number };
    return { id: r.id, projection: JSON.parse(r.projection) as Projection, deliveryStatus: r.delivery_status,
      lastError: r.last_error, threadId: r.thread_id, guildId: r.guild_id, threadIntent: !!r.thread_intent,
      cardId: r.card_id, cardIntent: !!r.card_intent, deliveredRevision: r.delivered_revision };
  }
  async find(key: string): Promise<Dialogue | null> { await this.schema(); return this.decode(await queryOne(this.db, "SELECT * FROM sprint_dialogues WHERE dialogue_key=?", [key])); }
  async byId(id: string): Promise<Dialogue | null> { await this.schema(); return this.decode(await queryOne(this.db, "SELECT * FROM sprint_dialogues WHERE id=?", [id])); }
  async byThread(id: string): Promise<Dialogue | null> { await this.schema(); return this.decode(await queryOne(this.db, "SELECT * FROM sprint_dialogues WHERE thread_id=?", [id])); }
  async list(): Promise<Dialogue[]> { await this.schema(); return (await this.db.query("SELECT * FROM sprint_dialogues ORDER BY rowid")).map(r => this.decode(r)!); }
  async pending(): Promise<Dialogue[]> { await this.schema(); return (await this.db.query("SELECT * FROM sprint_dialogues WHERE delivery_status!='delivered' AND next_attempt_at<=? ORDER BY rowid LIMIT 50", [Date.now()])).map(r => this.decode(r)!); }
  async publish(input: Projection): Promise<Dialogue> {
    return await this.transaction(async (repo) => {
      const existing = await repo.find(input.dialogueKey);
      assertProjectionVersion(existing?.projection ?? null, input);
      if (existing?.projection.revision === input.revision) return existing;
      const value = canonicalProjection(input);
      const id = createHash("sha256").update(input.dialogueKey).digest("hex").slice(0, 24);
      await repo.db.exec(`INSERT INTO sprint_dialogues (id, dialogue_key, projection) VALUES (?,?,?)
        ON CONFLICT(dialogue_key) DO UPDATE SET projection=excluded.projection, delivery_status='pending', last_error=NULL`, [id, input.dialogueKey, value]);
      if (!existing || existing.projection.phase !== input.phase || existing.projection.held !== input.held || existing.projection.closed !== input.closed) {
        await repo.db.exec("INSERT INTO sprint_dialogue_notices (id,dialogue_id,projection) VALUES (?,?,?)", [`${id}:${input.revision}`, id, value]);
      }
      return (await repo.find(input.dialogueKey))!;
    });
  }
  async surface(guildId: string): Promise<{ forumId: string | null; intent: boolean }> {
    await this.schema();
    const r = await queryOne<{ forum_id: string | null; intent: number }>(this.db, "SELECT forum_id, intent FROM sprint_dialogue_surfaces WHERE guild_id=?", [guildId]);
    return { forumId: r?.forum_id ?? null, intent: !!r?.intent };
  }
  async claimForum(guildId: string): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("INSERT INTO sprint_dialogue_surfaces (guild_id,intent) VALUES (?,1) ON CONFLICT(guild_id) DO UPDATE SET intent=1 WHERE sprint_dialogue_surfaces.intent=0 AND sprint_dialogue_surfaces.forum_id IS NULL AND sprint_dialogue_surfaces.next_attempt_at<=?", [guildId, Date.now()])).changes === 1;
  }
  async forumRejected(guildId: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogue_surfaces SET intent=0,next_attempt_at=? WHERE guild_id=? AND forum_id IS NULL", [Date.now() + 60000, guildId]); }
  async threadRejected(id: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogues SET thread_intent=0 WHERE id=? AND thread_id IS NULL", [id]); }
  async saveForum(guildId: string, forumId: string): Promise<void> {
    await this.schema();
    await this.db.exec("INSERT INTO sprint_dialogue_surfaces (guild_id,forum_id,intent) VALUES (?,?,1) ON CONFLICT(guild_id) DO UPDATE SET forum_id=excluded.forum_id", [guildId, forumId]);
  }
  async claimThread(id: string): Promise<boolean> { await this.schema(); return (await this.db.exec("UPDATE sprint_dialogues SET thread_intent=1,delivery_status='unknown' WHERE id=? AND thread_intent=0 AND thread_id IS NULL", [id])).changes === 1; }
  async saveThread(id: string, guildId: string, threadId: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogues SET guild_id=?,thread_id=? WHERE id=?", [guildId, threadId, id]); }
  async claimCard(id: string): Promise<boolean> { await this.schema(); return (await this.db.exec("UPDATE sprint_dialogues SET card_intent=1 WHERE id=? AND card_intent=0 AND card_id IS NULL", [id])).changes === 1; }
  async saveCard(id: string, revision: number, messageId: string): Promise<void> {
    await this.schema();
    await this.db.exec(`UPDATE sprint_dialogues SET card_id=?, delivered_revision=?,
      delivery_status=CASE WHEN ${dialectOf(this.db).jsonNumber("projection", "$.revision")}=? THEN 'delivered' ELSE 'pending' END,
      last_error=NULL WHERE id=?`, [messageId, revision, revision, id]);
  }
  async deliveryError(id: string, status: DeliveryStatus, error: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogues SET delivery_status=?,last_error=?,next_attempt_at=? WHERE id=?", [status, error.slice(0, 2000), Date.now() + 60000, id]); }
  async deliveryReady(id: string): Promise<boolean> { await this.schema(); const r = await queryOne<{ next_attempt_at: number }>(this.db, "SELECT next_attempt_at FROM sprint_dialogues WHERE id=?", [id]); return !!r && r.next_attempt_at <= Date.now(); }
  async noticeDeliveries(): Promise<PhaseNotice[]> { await this.schema(); return (await this.db.query("SELECT * FROM sprint_dialogue_notices WHERE delivered=0 ORDER BY rowid LIMIT 50")).map(raw => {
    const r = raw as { id: string; dialogue_id: string; projection: string; delivered: number; intent: number };
    return { id: r.id, dialogueId: r.dialogue_id, projection: JSON.parse(r.projection), delivered: !!r.delivered, intent: !!r.intent };
  }); }
  async claimNotice(id: string): Promise<boolean> { await this.schema(); return (await this.db.exec("UPDATE sprint_dialogue_notices SET intent=1 WHERE id=? AND intent=0", [id])).changes === 1; }
  async noticeDelivered(id: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogue_notices SET delivered=1 WHERE id=?", [id]); }
  async noticeRejected(id: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogue_notices SET intent=0 WHERE id=? AND delivered=0", [id]); }
  async addEvent(dialogue: Dialogue, event: HumanEvent): Promise<EventRecord> {
    return await this.transaction(async (repo) => {
      const old = await repo.event(event.eventId);
      if (old) { if (JSON.stringify(old.event) !== JSON.stringify(event)) throw new DialogueConflict("応答IDの内容が一致しません。"); return old; }
      const current = await repo.byId(dialogue.id);
      if (!current || current.projection.revision !== event.revision || current.projection.sourceFingerprint !== event.sourceFingerprint) throw new DialogueConflict("提示が更新されています。最新カードから回答してください。");
      await repo.db.exec("INSERT INTO sprint_dialogue_events (id,dialogue_id,event) VALUES (?,?,?)", [event.eventId, dialogue.id, JSON.stringify(event)]);
      return (await repo.event(event.eventId))!;
    });
  }
  async issueChoice(ticket: { id: string; dialogueId: string; userId: string; guildId: string; threadId: string; revision: number; action: string; expiresAt: number }): Promise<void> {
    await this.schema();
    const dialogue = await this.byId(ticket.dialogueId);
    if (!dialogue || dialogue.projection.closed || dialogue.projection.revision !== ticket.revision) throw new DialogueConflict("終了済みまたは更新済みのスプリントには回答できません。");
    await this.db.exec("INSERT INTO sprint_dialogue_choices (id,dialogue_id,user_id,guild_id,thread_id,revision,action,expires_at) VALUES (?,?,?,?,?,?,?,?)",
      [ticket.id, ticket.dialogueId, ticket.userId, ticket.guildId, ticket.threadId, ticket.revision, ticket.action, ticket.expiresAt]);
  }
  async consumeChoice(ticketId: string, input: { eventId: string; userId: string; guildId: string; threadId: string; reason: string; taskIds: string[]; now: number }): Promise<EventRecord> {
    return await this.transaction(async (repo) => {
      const t = await queryOne<{ dialogue_id: string; user_id: string; guild_id: string; thread_id: string; revision: number; action: HumanEvent['action']; expires_at: number; event_id: string | null }>(repo.db, "SELECT * FROM sprint_dialogue_choices WHERE id=?", [ticketId]);
      if (!t || t.user_id !== input.userId || t.guild_id !== input.guildId || t.thread_id !== input.threadId || t.expires_at < input.now) throw new DialogueConflict("回答の本人・対象または有効期限を確認できません。最新カードから回答してください。");
      if (t.event_id) { if (t.event_id !== input.eventId) throw new DialogueConflict("この回答は既に受け付けました。"); return (await repo.event(t.event_id))!; }
      const d = await repo.byId(t.dialogue_id);
      if (!d || d.projection.closed || d.projection.revision !== t.revision) throw new DialogueConflict("終了済みまたは提示内容が更新されています。最新カードから回答してください。");
      if (input.taskIds.some(id => !d.projection.taskIds.includes(id))) throw new DialogueConflict("対象タスクが現在のスプリントにありません。");
      if (t.action === 'reject' && d.projection.phase !== 'planning' && !input.taskIds.length) throw new DialogueConflict("差し戻し対象のタスクIDが必要です。");
      const event: HumanEvent = { eventId: input.eventId, dialogueKey: d.projection.dialogueKey, teamId: d.projection.teamId, sprintId: d.projection.sprintId,
        revision: t.revision, sourceFingerprint: d.projection.sourceFingerprint, action: t.action, reason: input.reason, taskIds: input.taskIds,
        actor: { discordUserId: input.userId, discordGuildId: input.guildId }, occurredAt: new Date(input.now).toISOString() };
      const result = await repo.addEvent(d, event);
      await repo.db.exec("UPDATE sprint_dialogue_choices SET event_id=? WHERE id=?", [event.eventId, ticketId]);
      return result;
    });
  }
  private decodeEvent(raw: unknown): EventRecord {
    const r = raw as { event: string; acknowledgement: string | null; delivered: number; intent: number };
    return { event: JSON.parse(r.event), acknowledgement: r.acknowledgement ? JSON.parse(r.acknowledgement) : null, delivered: !!r.delivered, intent: !!r.intent };
  }
  async event(id: string): Promise<EventRecord | null> { await this.schema(); const r = await queryOne(this.db, "SELECT * FROM sprint_dialogue_events WHERE id=?", [id]); return r ? this.decodeEvent(r) : null; }
  async pendingEvents(limit = 100): Promise<HumanEvent[]> { await this.schema(); return (await this.db.query("SELECT * FROM sprint_dialogue_events WHERE acknowledgement IS NULL ORDER BY rowid LIMIT ?", [limit])).map(r => this.decodeEvent(r).event); }
  async resultDeliveries(): Promise<EventRecord[]> { await this.schema(); return (await this.db.query("SELECT * FROM sprint_dialogue_events WHERE acknowledgement IS NOT NULL AND delivered=0 ORDER BY rowid LIMIT 50")).map(r => this.decodeEvent(r)); }
  async acknowledge(id: string, value: Acknowledgement): Promise<EventRecord> {
    return await this.transaction(async (repo) => {
      const existing = await repo.event(id);
      if (!existing) throw new DialogueConflict("応答が見つかりません。");
      if (existing.acknowledgement && JSON.stringify(existing.acknowledgement) !== JSON.stringify(value)) throw new DialogueConflict("反映結果が既存記録と一致しません。");
      await repo.db.exec("UPDATE sprint_dialogue_events SET acknowledgement=? WHERE id=? AND acknowledgement IS NULL", [JSON.stringify(value), id]);
      return (await repo.event(id))!;
    });
  }
  async claimResult(id: string): Promise<boolean> { await this.schema(); return (await this.db.exec("UPDATE sprint_dialogue_events SET intent=1 WHERE id=? AND intent=0", [id])).changes === 1; }
  async resultRejected(id: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogue_events SET intent=0 WHERE id=? AND delivered=0", [id]); }
  async resultDelivered(id: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogue_events SET delivered=1 WHERE id=?", [id]); }
  async enqueueConversation(id: string, dialogueId: string, prompt: string, now: number): Promise<void> {
    await this.transaction(async (repo) => {
      if (await queryOne(repo.db, "SELECT id FROM sprint_dialogue_conversations WHERE id=?", [id])) return;
      const count = await queryOne<{ n: number }>(repo.db, "SELECT count(*) AS n FROM sprint_dialogue_conversations WHERE status IN ('queued','running')");
      if ((count?.n ?? 0) >= 20) throw new DialogueConflict("相談の待ち行列が満杯です。時間を置いて投稿してください。");
      await repo.db.exec("INSERT INTO sprint_dialogue_conversations (id,dialogue_id,prompt,created_at) VALUES (?,?,?,?)", [id, dialogueId, prompt, now]);
    });
  }
  private decodeConversation(raw: unknown): Conversation {
    const r = raw as { id: string; dialogue_id: string; prompt: string; status: Conversation['status']; output: string; created_at: number; started_at: number | null; delivered: number; intent: number };
    return { id: r.id, dialogueId: r.dialogue_id, prompt: r.prompt, status: r.status, output: r.output, createdAt: r.created_at, startedAt: r.started_at, delivered: !!r.delivered, intent: !!r.intent };
  }
  async claimConversation(now: number): Promise<Conversation | null> {
    return await this.transaction(async (repo) => {
      await repo.db.exec("UPDATE sprint_dialogue_conversations SET status='unknown',output='相談の生成が中断しました。結果不明のため自動再実行していません。改めて相談内容を投稿してください。' WHERE status='running' AND started_at<?", [now - 180000]);
      if (await queryOne(repo.db, "SELECT id FROM sprint_dialogue_conversations WHERE status='running'")) return null;
      const r = await queryOne(repo.db, "SELECT * FROM sprint_dialogue_conversations WHERE status='queued' ORDER BY rowid LIMIT 1");
      if (!r) return null;
      const row = repo.decodeConversation(r);
      await repo.db.exec("UPDATE sprint_dialogue_conversations SET status='running',started_at=? WHERE id=?", [now, row.id]);
      return { ...row, status: 'running' as const, startedAt: now };
    });
  }
  async finishConversation(id: string, output: string, unknown = false): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogue_conversations SET status=?,output=? WHERE id=? AND status='running'", [unknown ? 'unknown' : 'completed', output.slice(0, 16000), id]); }
  async conversationDeliveries(): Promise<Conversation[]> { await this.schema(); return (await this.db.query("SELECT * FROM sprint_dialogue_conversations WHERE status IN ('completed','unknown') AND delivered=0 ORDER BY rowid LIMIT 50")).map(r => this.decodeConversation(r)); }
  async recentConversation(dialogueId: string): Promise<Conversation[]> { await this.schema(); return (await this.db.query("SELECT * FROM sprint_dialogue_conversations WHERE dialogue_id=? AND status='completed' ORDER BY rowid DESC LIMIT 6", [dialogueId])).map(r => this.decodeConversation(r)).reverse(); }
  async claimConversationDelivery(id: string): Promise<boolean> { await this.schema(); return (await this.db.exec("UPDATE sprint_dialogue_conversations SET intent=1 WHERE id=? AND intent=0", [id])).changes === 1; }
  async conversationRejected(id: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogue_conversations SET intent=0 WHERE id=? AND delivered=0", [id]); }
  async conversationDelivered(id: string): Promise<void> { await this.schema(); await this.db.exec("UPDATE sprint_dialogue_conversations SET delivered=1 WHERE id=?", [id]); }
}
