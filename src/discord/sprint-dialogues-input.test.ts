import Database from 'better-sqlite3';
import { type Interaction, type Message } from 'discord.js';
import { expect, it, vi } from 'vitest';
import { SprintDialoguesRepository } from '../sprint-dialogues/repository.js';
import { sprintDialogueInput } from './sprint-dialogues-input.js';
import { sprintCard } from './sprint-dialogues-card.js';
import { testDbPort } from "../../tests/helpers/db.js";

it('ignores bot and webhook commentary and only issues an identity-bound ticket from the current bot card', async () => {
  const db = new Database(':memory:');
  try {
    const repo = new SprintDialoguesRepository(testDbPort(db)); const d = await repo.publish({ version: 1, dialogueKey: 'actio:t:s', teamId: 't', sprintId: 's', sprintName: 'Sprint', phase: 'acceptance', revision: 1,
      sourceFingerprint: 'a'.repeat(64), held: false, closed: false, reason: '実装完了', summary: '確認', taskIds: ['task'], actioPath: '/tasks/planning' });
    await repo.saveThread(d.id, 'guild', 'thread'); await repo.saveCard(d.id, 1, 'card');
    const handler = sprintDialogueInput({ repo, guildId: 'guild', botId: 'bot', allowed: () => true, stopped: () => false });
    const base = { guildId: 'guild', channelId: 'thread', id: 'message', content: '承認', reply: vi.fn(), react: vi.fn() };
    await handler.message({ ...base, author: { id: 'bot', bot: true } } as unknown as Message);
    await handler.message({ ...base, author: { id: 'human', bot: false }, webhookId: 'hook' } as unknown as Message);
    expect(await repo.claimConversation(Date.now())).toBeNull(); expect(await repo.pendingEvents()).toHaveLength(0);
    const showModal = vi.fn(); const reply = vi.fn();
    const button = { isButton: () => true, isModalSubmit: () => false, guildId: 'guild', channelId: 'thread', user: { id: 'human', bot: false },
      customId: `sd:${d.id}:1:hold`, message: { id: 'card', author: { id: 'bot' }, webhookId: null }, showModal, reply };
    await handler.interaction(button as unknown as Interaction);
    expect(showModal).toHaveBeenCalledTimes(1); expect(await repo.pendingEvents()).toHaveLength(0);
    const ticketId = showModal.mock.calls[0]![0].data.custom_id.slice(4);
    const input = { eventId: 'event', userId: 'wrong-human', guildId: 'guild', threadId: 'thread', taskIds: [], reason: '確認', now: Date.now() };
    await expect(repo.consumeChoice(ticketId, input)).rejects.toThrow();
    await repo.publish({ ...d.projection, revision: 2, closed: true });
    await expect(repo.consumeChoice(ticketId, { ...input, userId: 'human' })).rejects.toThrow();
    await handler.interaction(button as unknown as Interaction);
    expect(showModal).toHaveBeenCalledTimes(1); expect(reply).toHaveBeenCalledTimes(1);
    const card = sprintCard((await repo.byId(d.id))!, 'https://actio.example');
    expect(card.content).toContain('完了'); expect(card.components[0]?.components).toHaveLength(1);
  } finally { db.close(); }
});

it('confirms an approve button press immediately without a reason modal', async () => {
  const db = new Database(':memory:');
  try {
    const repo = new SprintDialoguesRepository(testDbPort(db)); const d = await repo.publish({ version: 1, dialogueKey: 'actio:t:s', teamId: 't', sprintId: 's', sprintName: 'Sprint', phase: 'planning', revision: 3,
      sourceFingerprint: 'b'.repeat(64), held: false, closed: false, reason: '計画', summary: '確認', taskIds: [], actioPath: '/tasks/planning' });
    await repo.saveThread(d.id, 'guild', 'thread'); await repo.saveCard(d.id, 3, 'card');
    const handler = sprintDialogueInput({ repo, guildId: 'guild', botId: 'bot', allowed: () => true, stopped: () => false });
    const showModal = vi.fn(); const reply = vi.fn();
    await handler.interaction({ isButton: () => true, isModalSubmit: () => false, guildId: 'guild', channelId: 'thread', id: 'press', user: { id: 'human', bot: false },
      customId: `sd:${d.id}:3:approve`, message: { id: 'card', author: { id: 'bot' }, webhookId: null }, showModal, reply } as unknown as Interaction);
    expect(showModal).not.toHaveBeenCalled(); expect(reply).toHaveBeenCalledTimes(1);
    const events = await repo.pendingEvents();
    expect(events).toHaveLength(1);
    expect(events[0]).toMatchObject({ eventId: 'discord:guild:press', action: 'approve', revision: 3, taskIds: [], actor: { discordUserId: 'human' } });
    expect(events[0]!.reason.length).toBeGreaterThan(0);
  } finally { db.close(); }
});

it('routes a message to the sprint surface only for threads read at the last refresh', async () => {
  const db = new Database(':memory:');
  try {
    const repo = new SprintDialoguesRepository(testDbPort(db));
    const handler = sprintDialogueInput({ repo, guildId: 'guild', botId: 'bot', allowed: () => true, stopped: () => false });
    const message = (channelId: string, guildId = 'guild') => ({ guildId, channelId } as unknown as Message);
    const d = await repo.publish({ version: 1, dialogueKey: 'actio:t:s', teamId: 't', sprintId: 's', sprintName: 'Sprint', phase: 'acceptance', revision: 1,
      sourceFingerprint: 'a'.repeat(64), held: false, closed: false, reason: '実装完了', summary: '確認', taskIds: ['task'], actioPath: '/tasks/planning' });
    await repo.saveThread(d.id, 'guild', 'thread');
    // 振り分けは同期。 読み直す前のスレッドは他の受け口へ回す。
    expect(handler.handlesMessage(message('thread'))).toBe(false);
    await handler.refreshThreads();
    expect(handler.handlesMessage(message('thread'))).toBe(true);
    expect(handler.handlesMessage(message('other'))).toBe(false);
    expect(handler.handlesMessage(message('thread', 'other-guild'))).toBe(false);
  } finally { db.close(); }
});
