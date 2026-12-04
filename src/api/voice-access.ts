/**
 * 声の入出力 API の入口判定。loopback の直接接続か、既存の Web SSO を通った利用者だけを通す。
 * 公開の指令ブリッジには出さない (CC-VOICE-INV-03)。
 *
 * @implements spec/feature/voice-buddy.md §不変条件
 */
import { getConnInfo } from "@hono/node-server/conninfo";
import type { Context, MiddlewareHandler } from "hono";
import { isPublicRequest } from "../web-sso/policy.js";

export interface VoiceAccessDeps {
  remoteAddress?: (context: Context) => string | undefined;
}

const LOCAL_HOST = /^(?:localhost|127\.0\.0\.1|\[::1\])(?::\d+)?$/i;
const LOOPBACK = ["127.0.0.1", "::1", "::ffff:127.0.0.1"];

function remoteAddress(context: Context): string | undefined {
  try {
    return getConnInfo(context).remote.address;
  } catch {
    return undefined; // Requests with no transport identity are not trusted as loopback.
  }
}

export function voiceAccess(deps: VoiceAccessDeps): MiddlewareHandler {
  return async (c, next) => {
    c.header("cache-control", "no-store");
    const identity = c.get("concordiaWebIdentity");
    const host = c.req.header("host") ?? new URL(c.req.url).host;
    const remote = (deps.remoteAddress ?? remoteAddress)(c);
    const local = LOCAL_HOST.test(host) && LOOPBACK.includes(remote ?? "")
      && !isPublicRequest("invalid.voice", name => c.req.header(name))
      && !["forwarded", "x-forwarded-for", "x-forwarded-host"].some(name => c.req.header(name));
    if (!identity && !local) return c.json({ error: "voice_access_denied" }, 403);
    const origin = c.req.header("origin");
    if (origin) {
      const expected = `${identity ? "https:" : new URL(c.req.url).protocol}//${host}`;
      if (origin !== expected) return c.json({ error: "voice_origin_denied" }, 403);
    }
    if (c.req.header("sec-fetch-site") === "cross-site") return c.json({ error: "voice_origin_denied" }, 403);
    await next();
  };
}
