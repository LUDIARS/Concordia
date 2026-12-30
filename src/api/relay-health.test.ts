import { describe, expect, it } from "vitest";
import { buildRelayHealthSnapshot } from "../discord/relay-health/stall-snapshot.js";
import { relayHealthRouter } from "./relay-health.js";
import { createRelayDropRecorder } from "../discord/relay-health/drop-recorder.js";
import type { RelayStallRepo } from "../discord/relay-health/stall-repo.js";

const NOW_MS = 1_800_000_000_000;

function repoWith(messages: Array<{ id: number; ts: number; deliveredTs: number | null }>): RelayStallRepo {
  return {
    listBoundSessions: () => [{ sessionId: "lictor-aaaaaaaa-1", channelId: "ch1" }],
    expectedMessages: () => messages,
    lastDeliveredTs: () => null,
  };
}

describe("GET /v1/discord/relay-health", () => {
  it("returns the stalled session with its undelivered count and no body text", async () => {
    const drops = createRelayDropRecorder();
    drops.record({ sessionId: "lictor-aaaaaaaa-1", reason: "no_webhook", path: "session.message" });
    const app = relayHealthRouter({ snapshot: (nowSec) => buildRelayHealthSnapshot({ nowSec, repo: repoWith([{ id: 1, ts: NOW_MS / 1000 - 1000, deliveredTs: null }]), drops }), now: () => NOW_MS });
    const res = await app.request("/relay-health");
    expect(res.status).toBe(200);
    expect(res.headers.get("cache-control")).toBe("no-store");
    const body = await res.json() as { summary: { stalled: number }; sessions: Array<{ state: string; undelivered: number; likelyReasons: string[] }> };
    expect(body.summary.stalled).toBe(1);
    expect(body.sessions[0]).toMatchObject({ state: "stalled", undelivered: 1, likelyReasons: ["no_webhook"] });
  });

  it("is read-only: only GET exists", async () => {
    const app = relayHealthRouter({ snapshot: (nowSec) => buildRelayHealthSnapshot({ nowSec, repo: repoWith([]), drops: createRelayDropRecorder() }), now: () => NOW_MS });
    for (const method of ["POST", "PUT", "PATCH", "DELETE"]) {
      const res = await app.request("/relay-health", { method });
      expect(res.status).toBe(404);
    }
  });
});
