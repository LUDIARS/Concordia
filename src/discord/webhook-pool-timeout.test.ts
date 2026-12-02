/**
 * webhook を用意する待ちの上限の回帰テスト (spec/feature/discord-relay-health.md CC-RLYH-07)。
 *
 * 2026-12-02: 用意する待ちが返らないセッションで、 以後の送信が同じ待ちを使い回して無言で止まった疑いがある。
 * 上限を超えたら null を返して待ちを捨て、 次の送信は新しくやり直す。
 *
 * @implements CC-RLYH-07
 */

import { ChannelType } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import { WebhookPool } from "./webhook-pool.js";

const THREAD_ID = "1577143237389328507";
const FORUM_ID = "1526978044647178351";
const LIMIT_MS = 30;

const threadRow = {
  session_id: "s1", channel_id: THREAD_ID, channel_kind: "thread", status: "active",
  webhook_id: "123456789012345678", webhook_token: "tok",
};

function makeThreadGuild(hangFirstFetch: boolean) {
  let calls = 0;
  const fetch = vi.fn(async (id: string) => {
    calls += 1;
    if (hangFirstFetch && calls === 1) return new Promise(() => undefined);
    if (id === THREAD_ID) return { id: THREAD_ID, type: ChannelType.PublicThread, parentId: FORUM_ID };
    if (id === FORUM_ID) return { id: FORUM_ID, type: ChannelType.GuildForum };
    return null;
  });
  return { guild: { channels: { cache: new Map(), fetch }, client: { user: { id: "bot" } } }, fetch };
}

function makePool(guild: unknown, row: unknown, onPrepareTimeout?: (info: { sessionId?: string; channelId?: string }) => void) {
  const repo = { findBySessionId: vi.fn(() => row), setWebhook: vi.fn() };
  return new WebhookPool(guild as never, repo as never, { prepareTimeoutMs: LIMIT_MS, onPrepareTimeout });
}

describe("webhook preparation time limit", () => {
  it("returns null after the limit, reports the timeout once, and recovers on the next call", async () => {
    const { guild } = makeThreadGuild(true);
    const onTimeout = vi.fn();
    const pool = makePool(guild, threadRow, onTimeout);

    expect(await pool.getForSession("s1")).toBeNull();
    expect(onTimeout).toHaveBeenCalledTimes(1);
    expect(onTimeout).toHaveBeenCalledWith({ sessionId: "s1" });

    // The hung wait was discarded: the next send starts over and succeeds.
    const client = await pool.getForSession("s1");
    expect(client).not.toBeNull();
    expect(onTimeout).toHaveBeenCalledTimes(1);
  });

  it("lets concurrent callers share the single bounded wait", async () => {
    const { guild, fetch } = makeThreadGuild(true);
    const onTimeout = vi.fn();
    const pool = makePool(guild, threadRow, onTimeout);

    const results = await Promise.all([pool.getForSession("s1"), pool.getForSession("s1"), pool.getForSession("s1")]);
    expect(results).toEqual([null, null, null]);
    expect(fetch).toHaveBeenCalledTimes(1);
    expect(onTimeout).toHaveBeenCalledTimes(1);
  });

  it("does not report anything when preparation finishes in time", async () => {
    const { guild } = makeThreadGuild(false);
    const onTimeout = vi.fn();
    const pool = makePool(guild, threadRow, onTimeout);
    expect(await pool.getForSession("s1")).not.toBeNull();
    expect(onTimeout).not.toHaveBeenCalled();
  });

  it("still returns null when the timeout hook throws", async () => {
    const { guild } = makeThreadGuild(true);
    const pool = makePool(guild, threadRow, () => { throw new Error("hook broke"); });
    expect(await pool.getForSession("s1")).toBeNull();
  });

  it("bounds the channel-level webhook lookup too, and clears it so the next call works", async () => {
    const channelId = "555555555555555555";
    let hang = true;
    const fetchWebhooks = vi.fn(async () => {
      if (hang) return new Promise(() => undefined);
      return [{ id: "123456789012345678", token: "tok-existing", name: "Concordia", owner: { id: "bot" } }];
    });
    const channel = { id: channelId, type: ChannelType.GuildText, fetchWebhooks, createWebhook: vi.fn() };
    const guild = { channels: { cache: new Map([[channelId, channel]]), fetch: vi.fn() }, client: { user: { id: "bot" } } };
    const row = { session_id: "s2", channel_id: channelId, channel_kind: "channel", status: "active", webhook_id: null, webhook_token: null };
    const onTimeout = vi.fn();
    const pool = makePool(guild, row, onTimeout);

    expect(await pool.getForSession("s2")).toBeNull();
    expect(onTimeout).toHaveBeenCalled();

    hang = false;
    expect(await pool.getForSession("s2")).not.toBeNull();
  });
});
