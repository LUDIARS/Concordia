import { Hono } from "hono";
import { expect, it, vi } from "vitest";
import { MAX_UTTERANCE_BODY } from "../voice/wav.js";
import { voiceRouter, type VoiceApiDeps } from "./voice.js";

const UUID = "a3cee002-8e56-43ff-be4a-40567ec42a04";

function fixture(address = "127.0.0.1", sso = false) {
  const service = {
    utterance: vi.fn(async () => ({ state: "ignored" as const })),
    confirm: async () => ({ state: "cancelled" as const, say: "やめました。" }),
    cancel: async () => ({ state: "cancelled" as const, say: "やめました。" }),
    status: async () => ({
      enabled: true, stt: true, tts: false, wake_phrases: ["Cc"], confirm_window_ms: 5000, followup_window_ms: 30_000, reason: null,
    }),
  } satisfies VoiceApiDeps["service"];
  const app = new Hono();
  if (sso) app.use("*", async (c, next) => {
    c.set("concordiaWebIdentity", { organizationId: "org", organizationRole: "owner", userId: "user", projectKey: "cc", expiresAt: 10 });
    await next();
  });
  app.route("/v1/voice", voiceRouter({ service, remoteAddress: () => address, notices: after => ({ cursor: after, notices: [] }) }));
  return { app, service };
}

function wav(samples: number): string {
  const bytes = Buffer.alloc(44 + samples * 2);
  bytes.write("RIFF", 0);
  bytes.writeUInt32LE(bytes.length - 8, 4);
  bytes.write("WAVEfmt ", 8);
  bytes.writeUInt32LE(16, 16);
  bytes.writeUInt16LE(1, 20);
  bytes.writeUInt16LE(1, 22);
  bytes.writeUInt32LE(16000, 24);
  bytes.writeUInt32LE(32000, 28);
  bytes.writeUInt16LE(2, 32);
  bytes.writeUInt16LE(16, 34);
  bytes.write("data", 36);
  bytes.writeUInt32LE(samples * 2, 40);
  return bytes.toString("base64");
}

function utterance(app: Hono, audio: string, id = UUID) {
  return app.request("http://localhost/v1/voice/utterances", {
    method: "POST", headers: { "content-type": "application/json" },
    body: JSON.stringify({ utterance_id: id, audio_wav_base64: audio }),
  });
}

it("accepts loopback WAV and rejects invalid request IDs, format, cursor, and size", async () => {
  const { app, service } = fixture();
  expect((await utterance(app, wav(320))).status).toBe(200);
  expect((await utterance(app, wav(320), "invalid")).status).toBe(400);
  expect((await utterance(app, "AAAA")).status).toBe(400);
  expect((await utterance(app, wav(480_001))).status).toBe(413);
  expect((await utterance(app, "a".repeat(MAX_UTTERANCE_BODY))).status).toBe(413);
  expect((await app.request("http://localhost/v1/voice/notices?after=-1")).status).toBe(400);
  expect(service.utterance).toHaveBeenCalledTimes(1);
});

it("requires trusted loopback transport or the authenticated Web SSO identity", async () => {
  const url = "http://localhost/v1/voice/status";
  expect((await fixture("192.0.2.1").app.request(url, { headers: { host: "localhost" } })).status).toBe(403);
  expect((await fixture().app.request(url, { headers: { "cf-ray": "tunnel" } })).status).toBe(403);
  expect((await fixture().app.request(url, { headers: { origin: "https://example.com" } })).status).toBe(403);
  expect((await fixture("192.0.2.1", true).app.request("https://concordia.example/v1/voice/status")).status).toBe(200);
});
