// 永続 WS クライアント + stat-collect retry の挙動テスト.
//
// WS そのもの (net 接続) はここでは扱わず、 repo API レベルで
// 1) ws_clients 増減で sweeper.findStaleActive から除外されること
// 2) requeueForRetry が delivered_at をクリアして retries++ すること
// 3) markResponded で以降 requeue されなくなること
// を検証する.

import { describe, it, expect, beforeEach } from "vitest";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { SessionsRepo } from "../src/db/sessions-repo.js";
import { TasksRepo } from "../src/db/tasks-repo.js";

function fresh() {
  const db = makeTestDb();
  return { db, sessions: new SessionsRepo(testDbPort(db)), tasks: new TasksRepo(testDbPort(db)) };
}

async function makeSession(repo: SessionsRepo, id: string, lastSeen: number): Promise<void> {
  await repo.insertSession({
    id,
    provider: "claude-code",
    repo_path: "/repo",
    repo_origin: null,
    branch: null,
    host: "h",
    started_at: lastSeen,
    last_seen_at: lastSeen,
    transcript_path: null,
    metadata: null,
  });
}

describe("ws_clients gating", () => {
  let env: ReturnType<typeof fresh>;
  beforeEach(() => { env = fresh(); });

  it("findStaleActive excludes sessions with ws_clients > 0", async () => {
    const now = 100_000;
    const cutoff = now - 1800;
    await makeSession(env.sessions, "a", cutoff - 100); // 古い
    await makeSession(env.sessions, "b", cutoff - 100); // 古い

    // 何もしない時は両方 stale
    expect((await env.sessions.findStaleActive(cutoff)).map((s) => s.id).sort()).toEqual(["a", "b"]);

    // a に WS 接続が来た → stale から除外
    await env.sessions.incrementWsClients("a");
    expect((await env.sessions.findStaleActive(cutoff)).map((s) => s.id)).toEqual(["b"]);
  });

  it("incrementWsClients touches last_seen_at and accepts multiple clients", async () => {
    await makeSession(env.sessions, "a", 0);
    const c1 = env.sessions.incrementWsClients("a");
    const c2 = env.sessions.incrementWsClients("a");
    expect(await c1).toBe(1);
    expect(await c2).toBe(2);
    const row = (await env.sessions.findSession("a"))!;
    expect(row.ws_clients).toBe(2);
    expect(row.last_seen_at).toBeGreaterThan(0);
  });

  it("decrementWsClients floors at 0", async () => {
    await makeSession(env.sessions, "a", 0);
    await env.sessions.incrementWsClients("a"); // 1
    await env.sessions.decrementWsClients("a"); // 0
    await env.sessions.decrementWsClients("a"); // 0 (床)
    const row = (await env.sessions.findSession("a"))!;
    expect(row.ws_clients).toBe(0);
  });

  it("resetAllWsClients zeroes everything (boot-time integrity)", async () => {
    await makeSession(env.sessions, "a", 0);
    await makeSession(env.sessions, "b", 0);
    await env.sessions.incrementWsClients("a");
    await env.sessions.incrementWsClients("a");
    await env.sessions.incrementWsClients("b");
    expect(await env.sessions.resetAllWsClients()).toBe(2);
    expect((await env.sessions.findSession("a"))?.ws_clients).toBe(0);
    expect((await env.sessions.findSession("b"))?.ws_clients).toBe(0);
  });
});

describe("pending_tasks retry", () => {
  let env: ReturnType<typeof fresh>;
  beforeEach(() => { env = fresh(); });

  async function enqueueStat(sessionId: string): Promise<number> {
    const t = await env.tasks.enqueue({ session_id: sessionId, kind: "stat-collect", payload: {} });
    return t.id;
  }

  it("requeueForRetry returns nothing when no task delivered", async () => {
    enqueueStat("a");
    const r = await env.tasks.requeueForRetry({ kinds: ["stat-collect"] });
    expect(r).toHaveLength(0);
  });

  it("requeueForRetry returns delivered+stale tasks and clears delivered_at + bumps retries", async () => {
    enqueueStat("a");
    const pulled = await env.tasks.pull("a");
    expect(pulled).toHaveLength(1);
    const taskId = pulled[0].id;
    const deliveredAt = pulled[0].delivered_at!;

    // 直後は last_attempt_at が新しいので retry 対象外
    expect(await env.tasks.requeueForRetry({ kinds: ["stat-collect"] })).toHaveLength(0);

    // 5 分 + 1 秒経過したことに見立てる (now を渡す)
    const after = deliveredAt + 5 * 60 + 1;
    const requeued = await env.tasks.requeueForRetry({ kinds: ["stat-collect"], now: after });
    expect(requeued).toHaveLength(1);
    expect(requeued[0].id).toBe(taskId);
    expect(requeued[0].retries).toBe(1);

    // 再 pull で取れる
    const repulled = await env.tasks.pull("a");
    expect(repulled).toHaveLength(1);
    expect(repulled[0].id).toBe(taskId);
    expect(repulled[0].retries).toBe(1);
  });

  it("requeueForRetry stops after maxRetries", async () => {
    enqueueStat("a");
    let now = Math.floor(Date.now() / 1000);

    const MAX_RETRIES = 3; // tasks-repo DEFAULT_MAX_RETRIES と一致させる

    // retries が MAX_RETRIES (= 3) に到達するまでループ
    let lastRetries = 0;
    for (let i = 0; i < MAX_RETRIES; i++) {
      await env.tasks.pull("a");
      now += 5 * 60 + 1;
      const requeued = await env.tasks.requeueForRetry({ kinds: ["stat-collect"], now });
      expect(requeued).toHaveLength(1);
      lastRetries = requeued[0].retries;
    }
    // (a) retries がちょうど MAX_RETRIES に到達していること
    expect(lastRetries).toBe(MAX_RETRIES);

    // (b) 上限到達後: pull して再び stale にしてもう 1 回 requeueForRetry → 空を返す
    await env.tasks.pull("a");
    now += 5 * 60 + 1;
    const after = await env.tasks.requeueForRetry({ kinds: ["stat-collect"], now });
    expect(after).toHaveLength(0);
  });

  it("markResponded prevents further requeue", async () => {
    enqueueStat("a");
    const [pulled] = await env.tasks.pull("a");
    const deliveredAt = pulled.delivered_at!;
    await env.tasks.markResponded("a", ["stat-collect"]);

    const after = deliveredAt + 5 * 60 + 1;
    const requeued = await env.tasks.requeueForRetry({ kinds: ["stat-collect"], now: after });
    expect(requeued).toHaveLength(0);
  });

  it("requeueForRetry filters by kinds[]", async () => {
    await env.tasks.enqueue({ session_id: "a", kind: "stat-collect", payload: {} });
    await env.tasks.enqueue({ session_id: "a", kind: "chitchat-suggest", payload: {} });
    await env.tasks.pull("a");
    const after = Math.floor(Date.now() / 1000) + 5 * 60 + 1;

    // stat-collect のみ retry
    const r = await env.tasks.requeueForRetry({ kinds: ["stat-collect"], now: after });
    expect(r.map((t) => t.kind)).toEqual(["stat-collect"]);
  });
});
