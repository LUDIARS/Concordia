import { getConnInfo } from "@hono/node-server/conninfo";
import { Hono, type Context } from "hono";
import { bodyLimit } from "hono/body-limit";
import { z } from "zod";
import { isPublicRequest } from "../web-sso/policy.js";
import type { VoiceNotice } from "../voice/notices.js";
import type { VoiceService } from "../voice/service.js";
import { isUtteranceId } from "../voice/voice-request-key.js";
import { decodeVoiceWav, MAX_UTTERANCE_BODY } from "../voice/wav.js";

export interface VoiceApiDeps {
  service: Pick<VoiceService, "utterance" | "confirm" | "cancel" | "status">;
  notices(after: number): { notices: VoiceNotice[]; cursor: number };
  remoteAddress?: (context: Context) => string | undefined;
}

const Utterance = z.object({ utterance_id: z.string().refine(isUtteranceId), audio_wav_base64: z.string() }).strict();
const LOCAL_HOST = /^(?:localhost|127\.0\.0\.1|\[::1\])(?::\d+)?$/i;

function remoteAddress(context: Context): string | undefined {
  try {
    return getConnInfo(context).remote.address;
  } catch {
    return undefined; // Requests with no transport identity are not trusted as loopback.
  }
}

type VoiceEnv = { Variables: { voiceClient: string } };

export function voiceRouter(deps: VoiceApiDeps): Hono<VoiceEnv> {
  const app = new Hono<VoiceEnv>();
  app.use("*", async (c, next) => {
    c.header("cache-control", "no-store");
    const identity = c.get("concordiaWebIdentity");
    const host = c.req.header("host") ?? new URL(c.req.url).host;
    const remote = (deps.remoteAddress ?? remoteAddress)(c);
    const local = LOCAL_HOST.test(host) && ["127.0.0.1", "::1", "::ffff:127.0.0.1"].includes(remote ?? "")
      && !isPublicRequest("invalid.voice", name => c.req.header(name))
      && !["forwarded", "x-forwarded-for", "x-forwarded-host"].some(name => c.req.header(name));
    if (!identity && !local) return c.json({ error: "voice_access_denied" }, 403);
    const origin = c.req.header("origin");
    if (origin) {
      const expected = `${identity ? "https:" : new URL(c.req.url).protocol}//${host}`;
      if (origin !== expected) return c.json({ error: "voice_origin_denied" }, 403);
    }
    if (c.req.header("sec-fetch-site") === "cross-site") return c.json({ error: "voice_origin_denied" }, 403);
    const client = c.req.header("x-voice-client");
    if (client !== undefined && !isUtteranceId(client)) return c.json({ error: "invalid_voice_client" }, 400);
    c.set("voiceClient", JSON.stringify([identity?.organizationId, identity?.userId, client?.toLowerCase()]));
    await next();
  });

  app.post("/utterances", bodyLimit({ maxSize: MAX_UTTERANCE_BODY, onError: c => c.json({ error: "voice_audio_too_large" }, 413) }), async c => {
    if (!/^application\/json(?:\s*;|$)/i.test(c.req.header("content-type") ?? "")) {
      return c.json({ error: "invalid_voice_utterance" }, 415);
    }
    const parsed = Utterance.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_voice_utterance" }, 400);
    const audio = decodeVoiceWav(parsed.data.audio_wav_base64);
    if ("status" in audio) return c.json({ error: audio.status === 413 ? "voice_audio_too_large" : "invalid_voice_wav" }, audio.status);
    try {
      return c.json(await deps.service.utterance(c.get("voiceClient"), parsed.data.utterance_id.toLowerCase(), audio.wav));
    } finally {
      audio.wav.fill(0);
    }
  });

  for (const action of ["confirm", "cancel"] as const) {
    app.post(`/proposals/:id/${action}`, async c => {
      const id = c.req.param("id");
      if (!isUtteranceId(id)) return c.json({ error: "invalid_voice_proposal" }, 400);
      return c.json(await deps.service[action](c.get("voiceClient"), id.toLowerCase()));
    });
  }

  app.get("/notices", c => {
    const after = Number(c.req.query("after") ?? 0);
    if (!Number.isSafeInteger(after) || after < 0) return c.json({ error: "invalid_voice_cursor" }, 400);
    return c.json(deps.notices(after));
  });
  app.get("/status", async c => c.json(await deps.service.status()));
  return app;
}
