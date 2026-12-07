import { describe, expect, it, vi } from "vitest";
import { ENTER_KEY_TEXT } from "./enter-key.js";
import { injectSession } from "./session-inject.js";
import { INTERNAL_ACTOR_TOKEN_HEADER, setOutboundInternalActorToken } from "../shared/internal-actor-token.js";

describe("injectSession", () => {
  it("本体の inject にも Enter の補助にも内部トークンを付ける (personal-contract-auto-stop.md)", async () => {
    setOutboundInternalActorToken("internal");
    try {
      const fetchMock = vi.fn(async (_input: string | URL | Request, _init?: RequestInit) => new Response("ok"));
      await injectSession({
        concordiaUrl: "http://127.0.0.1:11111",
        sessionId: "s1",
        text: "hello",
        source: "discord:1",
        enterFallbackSource: "discord-enter-fallback",
        fetchImpl: fetchMock as unknown as typeof fetch,
      });
      expect(fetchMock).toHaveBeenCalledTimes(2);
      for (const call of fetchMock.mock.calls) {
        expect((call[1]?.headers as Record<string, string>)[INTERNAL_ACTOR_TOKEN_HEADER]).toBe("internal");
      }
    } finally {
      setOutboundInternalActorToken(null);
    }
  });

  it("posts the main inject and Codex Enter fallback through one policy", async () => {
    const fetchMock = vi.fn(async (_input: string | URL | Request, _init?: RequestInit) => new Response("ok"));
    const fetchImpl = fetchMock as unknown as typeof fetch;
    const result = await injectSession({
      concordiaUrl: "http://127.0.0.1:11111/",
      sessionId: "session/1",
      text: "hello",
      source: "discord:1",
      authorLabel: "Human",
      enterFallbackSource: "discord-enter-fallback",
      fetchImpl,
    });

    expect(result).toEqual({ ok: true });
    expect(fetchMock).toHaveBeenCalledTimes(2);
    expect(fetchMock.mock.calls[0]?.[0]).toBe("http://127.0.0.1:11111/v1/sessions/session%2F1/inject");
    expect(JSON.parse(String(fetchMock.mock.calls[0]?.[1]?.body))).toEqual({
      text: "hello",
      source: "discord:1",
      author_label: "Human",
    });
    expect(JSON.parse(String(fetchMock.mock.calls[1]?.[1]?.body))).toEqual({
      text: ENTER_KEY_TEXT,
      source: "discord-enter-fallback",
    });
  });

  it("does not send the fallback after an HTTP failure", async () => {
    const fetchImpl = vi.fn(async () => new Response("no", { status: 503 })) as unknown as typeof fetch;
    await expect(injectSession({
      concordiaUrl: "http://127.0.0.1:11111",
      sessionId: "s1",
      text: "hello",
      source: "slack:1",
      enterFallbackSource: "slack-enter-fallback",
      fetchImpl,
    })).resolves.toEqual({ ok: false, kind: "http", status: 503 });
    expect(fetchImpl).toHaveBeenCalledTimes(1);
  });

  it("keeps a successful main inject successful when the fallback transport fails", async () => {
    const fetchImpl = vi
      .fn()
      .mockResolvedValueOnce(new Response("ok"))
      .mockRejectedValueOnce(new Error("offline")) as unknown as typeof fetch;
    await expect(injectSession({
      concordiaUrl: "http://127.0.0.1:11111",
      sessionId: "s1",
      text: "hello",
      source: "slack:1",
      enterFallbackSource: "slack-enter-fallback",
      fetchImpl,
    })).resolves.toEqual({ ok: true });
  });

  it("carries the error code of an HTTP failure so callers can explain it", async () => {
    const fetchImpl = vi.fn(async () => new Response(JSON.stringify({ error: "session_not_connected" }), {
      status: 409, headers: { "content-type": "application/json" },
    })) as unknown as typeof fetch;
    await expect(injectSession({
      concordiaUrl: "http://127.0.0.1:11111",
      sessionId: "s1",
      text: "hello",
      source: "discord:1",
      fetchImpl,
    })).resolves.toEqual({ ok: false, kind: "http", status: 409, error: "session_not_connected" });
  });
});
