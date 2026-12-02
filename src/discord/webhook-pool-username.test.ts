/**
 * webhook の表示名の禁止語と、 送信失敗の要約の回帰テスト (spec/feature/discord-relay-health.md CC-RLYH-08)。
 *
 * 2026-12-02: 作業名に "Discord" を含むセッションは、 表示名がそのまま webhook に渡って Discord に拒否され、
 * 最初の 1 件以外の送信が全部失敗していた。 失敗の理由はログにも記録にも残らなかった。
 *
 * @implements CC-RLYH-08
 */

import { WebhookClient } from "discord.js";
import { afterEach, describe, expect, it, vi } from "vitest";
import { summarizeSendFailure, WebhookPool } from "./webhook-pool.js";

afterEach(() => { vi.unstubAllGlobals(); });

function makePool(): WebhookPool {
  return new WebhookPool({ channels: { cache: new Map() }, client: { user: { id: "bot" } } } as never, { findBySessionId: () => null } as never);
}

const client = () => new WebhookClient({ id: "123456789012345678", token: "tok" });

describe("webhook username sanitizing at the send boundary", () => {
  it("never sends a username containing discord or clyde, whoever supplied it", async () => {
    const fetchMock = vi.fn(async () => new Response(JSON.stringify({ id: "m1", channel_id: "c1" }), { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const pool = makePool();

    const result = await pool.send(client(), { content: "hello", username: "Sonnet 5.5 · [Cc] Discord の実装 / CLYDE" });

    expect(result).toEqual({ id: "m1", channelId: "c1" });
    const body = JSON.parse((fetchMock.mock.calls[0] as unknown as [string, { body: string }])[1].body) as { username: string };
    expect(body.username).not.toMatch(/discord|clyde/i);
    expect(body.username).toContain("ディスコード");
    expect(body.username).toContain("クライド");
  });

  it("leaves messages without a username untouched", async () => {
    const fetchMock = vi.fn(async () => new Response(JSON.stringify({ id: "m1" }), { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    await makePool().send(client(), { content: "hello" });
    const body = JSON.parse((fetchMock.mock.calls[0] as unknown as [string, { body: string }])[1].body) as { username?: string };
    expect(body.username).toBeUndefined();
  });
});

describe("send failure summary", () => {
  it("records only the HTTP status and Discord error code when Discord rejects a send", async () => {
    vi.stubGlobal("fetch", vi.fn(async () => new Response(
      JSON.stringify({ code: 50035, message: "Invalid Form Body", errors: { username: { _errors: [{ message: "Username cannot contain 'secret-name'" }] } } }),
      { status: 400 },
    )));
    const pool = makePool();
    const target = client();

    expect(await pool.send(target, { content: "hello", username: "ok" })).toBeNull();
    const detail = pool.lastSendFailureDetail(target);
    expect(detail).toBe("http=400 code=50035");
    expect(detail).not.toContain("secret-name");
  });

  it("has no detail for a webhook that never failed", () => {
    expect(makePool().lastSendFailureDetail(client())).toBeNull();
  });

  it("summarizes unknown failures without leaking their text", () => {
    expect(summarizeSendFailure("Discord webhook HTTP 429: {\"retry_after\": 3}")).toBe("http=429");
    expect(summarizeSendFailure("The operation was aborted due to timeout")).toBe("timeout");
    expect(summarizeSendFailure("Discord webhook token unavailable")).toBe("error");
  });
});
