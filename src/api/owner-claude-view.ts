import { timingSafeEqual } from "node:crypto";
import { open } from "node:fs/promises";
import { getConnInfo } from "@hono/node-server/conninfo";
import type { Context } from "hono";
import { ownerClaudePath } from "../cost/claude-owner-statusline.js";
import { hostWithoutPort } from "../web-sso/policy.js";

const LOCAL_HOSTS = new Set(["localhost", "127.0.0.1", "[::1]"]);
const LOCAL_PEERS = new Set(["127.0.0.1", "::1", "::ffff:127.0.0.1"]);
const PROXY_HEADERS = ["cf-ray", "cf-connecting-ip", "cf-access-jwt-assertion", "forwarded", "x-forwarded-for", "x-forwarded-host", "x-forwarded-proto", "x-real-ip"];
export async function ownerClaudeViewAuthorized(c: Context): Promise<boolean> {
  if (!ownerClaudePath() || c.get("concordiaWebIdentity") ||
      !LOCAL_HOSTS.has(hostWithoutPort(c.req.header("host"))) ||
      PROXY_HEADERS.some(name => c.req.header(name) !== undefined)) return false;
  try {
    if (!LOCAL_PEERS.has(getConnInfo(c).remote.address ?? "")) return false;
  } catch { return false; }
  const given = c.req.header("x-cc-owner-claude-view") ?? "";
  if (!/^[a-f0-9]{64}$/.test(given)) return false;
  try {
    const fd = await open(process.env.CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE!.trim(), "r");
    try {
      const info = await fd.stat();
      if (!info.isFile() || info.size > 128 || (process.platform !== "win32" &&
          ((info.mode & 0o077) !== 0 || info.uid !== process.getuid?.()))) return false;
      const expected = (await fd.readFile("utf8")).trim();
      return /^[a-f0-9]{64}$/.test(expected) &&
        timingSafeEqual(Buffer.from(expected, "hex"), Buffer.from(given, "hex"));
    } finally { await fd.close(); }
  } catch { return false; }
}
