import Database from "better-sqlite3";
import { afterEach, describe, expect, it } from "vitest";
import { SprintDialoguesRepository } from "./repository.js";
import type { Projection } from "./domain.js";
import { testDbPort } from "../../tests/helpers/db.js";
const projection: Projection = { version: 1, dialogueKey: 'actio:team:sprint', teamId: 'team', sprintId: 'sprint', sprintName: '目標', phase: 'acceptance', revision: 1,
  sourceFingerprint: 'a'.repeat(64), held: false, closed: false, reason: '全件実装完了', summary: 'タスクの確認', taskIds: ['task'], actioPath: '/tasks/planning?team=team&sprint=sprint' };
const databases: Database.Database[] = [];
afterEach(() => { for (const db of databases.splice(0)) db.close(); });
function setup() { const db = new Database(':memory:'); databases.push(db); return { db, repo: new SprintDialoguesRepository(testDbPort(db)) }; }
async function ticket(repo: SprintDialoguesRepository, id: string, user = 'human') {
  await repo.issueChoice({ id, dialogueId: (await repo.find(projection.dialogueKey))!.id, userId: user, guildId: 'guild', threadId: 'thread', revision: 1, action: 'reject', expiresAt: 20000 });
}
const answer = { eventId: 'discord:guild:interaction', userId: 'human', guildId: 'guild', threadId: 'thread', reason: '未達', taskIds: ['task'], now: 10000 };
describe('durable sprint dialogue ownership', () => {
  it('deduplicates equivalent projection retries and rejects changed or older revisions', async () => {
    const { repo } = setup(); const first = await repo.publish(projection);
    expect((await repo.publish({ ...projection, taskIds: ['task', 'task'] })).id).toBe(first.id);
    await expect(repo.publish({ ...projection, summary: '別資料' })).rejects.toThrow();
    await repo.publish({ ...projection, revision: 2 });
    await expect(repo.publish(projection)).rejects.toThrow();
  });
  it('persists unknown forum and thread intents across repository re-creation', async () => {
    const { repo, db } = setup(); const d = await repo.publish(projection);
    expect(await repo.claimForum('guild')).toBe(true); expect(await repo.claimThread(d.id)).toBe(true);
    const recovered = new SprintDialoguesRepository(testDbPort(db));
    expect(await recovered.claimForum('guild')).toBe(false); expect(await recovered.claimThread(d.id)).toBe(false);
    expect((await recovered.byId(d.id))?.deliveryStatus).toBe('unknown');
  });
  it('rejects other humans, expired tickets, stale cards and unknown task IDs', async () => {
    const { repo } = setup(); await repo.publish(projection); await ticket(repo, 'a');
    await expect(repo.consumeChoice('a', { ...answer, userId: 'other' })).rejects.toThrow();
    await expect(repo.consumeChoice('a', { ...answer, now: 21000 })).rejects.toThrow();
    await expect(repo.consumeChoice('a', { ...answer, taskIds: ['unrelated'] })).rejects.toThrow();
    await expect(repo.consumeChoice('a', { ...answer, taskIds: [] })).rejects.toThrow();
    await repo.publish({ ...projection, revision: 2 });
    await expect(repo.consumeChoice('a', answer)).rejects.toThrow();
    expect(await repo.pendingEvents()).toEqual([]);
  });
  it('stores genuine choice once, keeps pending until ack and rejects conflicting ack', async () => {
    const { repo } = setup(); await repo.publish(projection); await ticket(repo, 'a');
    const result = await repo.consumeChoice('a', answer);
    expect(await repo.consumeChoice('a', answer)).toEqual(result);
    await expect(repo.consumeChoice('a', { ...answer, eventId: 'second' })).rejects.toThrow();
    expect(await repo.pendingEvents()).toHaveLength(1);
    expect((await repo.pendingEvents())[0]?.actor).toEqual({ discordUserId: 'human', discordGuildId: 'guild' });
    const outcome = { outcome: 'rejected' as const, reason: 'Actioの本人を確認できません。Actio画面で回答してください。' };
    await repo.acknowledge(answer.eventId, outcome); await repo.acknowledge(answer.eventId, outcome);
    expect(await repo.pendingEvents()).toHaveLength(0); expect(await repo.resultDeliveries()).toHaveLength(1);
    await expect(repo.acknowledge(answer.eventId, { outcome: 'applied', reason: '矛盾' })).rejects.toThrow();
  });
  it('does not claim an active conversation twice and makes expired executions visibly unknown', async () => {
    const { repo } = setup(); const d = await repo.publish(projection);
    await repo.enqueueConversation('msg', d.id, '相談', 1); await repo.enqueueConversation('msg', d.id, '相談', 1);
    expect((await repo.claimConversation(2))?.id).toBe('msg'); expect(await repo.claimConversation(3)).toBeNull();
    expect(await repo.claimConversation(180003)).toBeNull();
    expect((await repo.conversationDeliveries())[0]).toMatchObject({ id: 'msg', status: 'unknown' });
  });
});
