/**
 * io-voice モジュールの HTTP 面 (/v1/io/*)。ブラウザの /voice 画面と Io の間を中継する。
 *
 * - 境界は旧音声バディと同じ: loopback か既存の Web SSO を通った利用者だけ (CC-VOICE-INV-03)。
 * - 音声・文字起こしは保存もログもしない。中継するだけ (CC-VOICE-INV-02)。
 * - Io の状態配信 (WebSocket) は、ブラウザ 1 接続ごとに 1 本開き、SSE で流す。
 *   Cc の既存 /ws と upgrade を取り合わないため、ブラウザ側は SSE にする。
 *
 * @implements spec/feature/voice-buddy.md §API
 */
import { Hono } from "hono";
import { bodyLimit } from "hono/body-limit";
import { streamSSE } from "hono/streaming";
import type WebSocket from "ws";
import { acceptIoEvent } from "../io-voice/event-policy.js";
import type { IoRelay, IoReply } from "../io-voice/relay.js";
import { voiceAccess, type VoiceAccessDeps } from "./voice-access.js";

/** Io の STT と同じ上限 (16 kHz モノラル 30 秒 + ヘッダ)。 */
export const MAX_IO_UTTERANCE_BYTES = 2 * 1024 * 1024;
const KEEPALIVE_MS = 20_000;
const UUID = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;

export interface IoVoiceApiDeps extends VoiceAccessDeps {
  relay: Pick<IoRelay, "utterance" | "played" | "cancel" | "status" | "events">;
}

function reply(c: { json: (body: unknown, status: number) => Response; body: (body: null, status: number) => Response },
               result: IoReply): Response {
  return result.status === 204 ? c.body(null, 204) : c.json(result.body ?? {}, result.status);
}

export function ioVoiceRouter(deps: IoVoiceApiDeps): Hono {
  const app = new Hono();
  app.use("*", voiceAccess(deps));

  app.post("/utterances", bodyLimit({ maxSize: MAX_IO_UTTERANCE_BYTES, onError: c => c.json({ error: "voice_audio_too_large" }, 413) }), async c => {
    if (!/^audio\/wav(?:\s*;|$)/i.test(c.req.header("content-type") ?? "")) return c.json({ error: "wav_required" }, 415);
    const id = c.req.header("x-io-utterance-id") ?? "";
    if (!UUID.test(id)) return c.json({ error: "invalid_utterance_id" }, 400);
    const wav = new Uint8Array(await c.req.arrayBuffer());
    try {
      return reply(c, await deps.relay.utterance(id.toLowerCase(), wav));
    } finally {
      wav.fill(0); // 音声を手元に残さない
    }
  });

  app.post("/speech/:id/played", async c => {
    const id = c.req.param("id");
    if (!UUID.test(id)) return c.json({ error: "invalid_speech_id" }, 400);
    return reply(c, await deps.relay.played(id.toLowerCase()));
  });

  app.post("/proposals/:id/cancel", async c => {
    const id = c.req.param("id");
    if (!UUID.test(id)) return c.json({ error: "invalid_proposal_id" }, 400);
    return reply(c, await deps.relay.cancel(id.toLowerCase()));
  });

  app.get("/status", async c => reply(c, await deps.relay.status()));

  app.get("/events", c => {
    const socket = deps.relay.events();
    if (!socket) return c.json({ error: "io_unconfigured" }, 503);
    return streamSSE(c, async stream => {
      await new Promise<void>(resolve => {
        let done = false;
        // writeSSE は書く前に非同期処理を挟む。順に積み、積んだ分を流し終えてから閉じる。
        let pending: Promise<void> = Promise.resolve();
        const finish = () => {
          if (done) return;
          done = true;
          clearInterval(keepalive);
          closeSocket(socket);
          void pending.then(() => resolve());
        };
        const keepalive = setInterval(() => void stream.write(": keepalive\n\n").catch(finish), KEEPALIVE_MS);
        socket.on("message", (data: WebSocket.RawData, binary: boolean) => {
          if (binary || done) return;
          const event = acceptIoEvent(data.toString());
          if (!event) return;
          pending = pending.then(() => stream.writeSSE({ event: event.type, data: JSON.stringify(event) })).catch(finish);
        });
        socket.on("close", finish);
        socket.on("error", finish);
        stream.onAbort(finish);
      });
    });
  });
  return app;
}

function closeSocket(socket: WebSocket): void {
  try {
    socket.close();
  } catch {
    socket.terminate(); // まだ接続中なら close できない
  }
}
