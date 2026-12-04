import { EventEmitter } from "node:events";
import { Hono } from "hono";
import { expect, it, vi } from "vitest";
import type WebSocket from "ws";
import { ioVoiceRouter, MAX_IO_UTTERANCE_BYTES, type IoVoiceApiDeps } from "./io-voice.js";

const UUID = "a3cee002-8e56-43ff-be4a-40567ec42a04";

class FakeSocket extends EventEmitter {
  closed = false;
  close() { this.closed = true; this.emit("close"); }
  terminate() { this.close(); }
}

function fixture(address = "127.0.0.1", sso = false) {
  const socket = new FakeSocket();
  const relay = {
    utterance: vi.fn(async () => ({ status: 202, body: { state: "queued", avatar: "listening" } })),
    played: vi.fn(async () => ({ status: 204, body: null })),
    cancel: vi.fn(async () => ({ status: 404, body: { error: "proposal_not_found" } })),
    status: vi.fn(async () => ({ status: 200, body: { awake: false, audio_source: "remote" } })),
    events: vi.fn(() => socket as unknown as WebSocket),
  } satisfies IoVoiceApiDeps["relay"];
  const app = new Hono();
  if (sso) app.use("*", async (c, next) => {
    c.set("concordiaWebIdentity", { organizationId: "org", organizationRole: "owner", userId: "user", projectKey: "cc", expiresAt: 10 });
    await next();
  });
  app.route("/v1/io", ioVoiceRouter({ relay, remoteAddress: () => address }));
  return { app, relay, socket };
}

function utterance(app: Hono, body: BodyInit, headers: Record<string, string> = {}) {
  return app.request("http://localhost/v1/io/utterances", {
    method: "POST", headers: { "content-type": "audio/wav", "x-io-utterance-id": UUID, ...headers }, body,
  });
}

it("relays a WAV utterance to Io and returns Io's 202 answer", async () => {
  const { app, relay } = fixture();
  const response = await utterance(app, new Uint8Array([1, 2, 3]));
  expect(response.status).toBe(202);
  expect(await response.json()).toEqual({ state: "queued", avatar: "listening" });
  expect(relay.utterance).toHaveBeenCalledWith(UUID, expect.any(Uint8Array));
});

it("rejects wrong media types, IDs and oversized audio before reaching Io", async () => {
  const { app, relay } = fixture();
  expect((await utterance(app, "x", { "content-type": "application/json" })).status).toBe(415);
  expect((await utterance(app, "x", { "x-io-utterance-id": "nope" })).status).toBe(400);
  expect((await utterance(app, new Uint8Array(MAX_IO_UTTERANCE_BYTES + 1))).status).toBe(413);
  expect((await app.request(`http://localhost/v1/io/speech/bad/played`, { method: "POST" })).status).toBe(400);
  expect(relay.utterance).not.toHaveBeenCalled();
});

it("passes played, cancel and status through with Io's status codes", async () => {
  const { app, relay } = fixture();
  expect((await app.request(`http://localhost/v1/io/speech/${UUID}/played`, { method: "POST" })).status).toBe(204);
  expect(relay.played).toHaveBeenCalledWith(UUID);
  expect((await app.request(`http://localhost/v1/io/proposals/${UUID}/cancel`, { method: "POST" })).status).toBe(404);
  const status = await app.request("http://localhost/v1/io/status");
  expect(await status.json()).toEqual({ awake: false, audio_source: "remote" });
});

it("streams only well-formed Io events as SSE and closes the Io socket with the stream", async () => {
  const { app, socket } = fixture();
  const response = await app.request("http://localhost/v1/io/events");
  expect(response.headers.get("content-type")).toContain("text/event-stream");
  const reader = response.body!.getReader();
  socket.emit("message", Buffer.from(JSON.stringify({ type: "avatar", state: "listening", awake: true })), false);
  socket.emit("message", Buffer.from(JSON.stringify({ type: "secret", text: "x" })), false);
  socket.emit("message", Buffer.from(JSON.stringify({ type: "speech", id: UUID, wav: "UklGRg==" })), false);
  socket.close();
  let text = "";
  for (;;) {
    const chunk = await reader.read();
    if (chunk.done) break;
    text += new TextDecoder().decode(chunk.value);
  }
  expect(text).toContain("event: avatar");
  expect(text).toContain("event: speech");
  expect(text).not.toContain("secret");
  expect(socket.closed).toBe(true);
});

it("requires trusted loopback transport or the authenticated Web SSO identity", async () => {
  const url = "http://localhost/v1/io/status";
  expect((await fixture("192.0.2.1").app.request(url, { headers: { host: "localhost" } })).status).toBe(403);
  expect((await fixture().app.request(url, { headers: { "cf-ray": "tunnel" } })).status).toBe(403);
  expect((await fixture().app.request(url, { headers: { origin: "https://example.com" } })).status).toBe(403);
  expect((await fixture("192.0.2.1", true).app.request("https://concordia.example/v1/io/status")).status).toBe(200);
});
