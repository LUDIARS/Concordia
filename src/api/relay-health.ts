/**
 * GET /v1/discord/relay-health — Discord への配達の状態 (読み取り専用)。
 *
 * セッションごとに ok / pending / stalled と、 未配達の件数・最後の配達の時刻・プロセス内の理由の集計を返す。
 * 発言の本文は返さない。 配達の再送や修復をする口は作らない (spec/feature/discord-relay-health.md CC-RLYH-06)。
 *
 * @implements CC-RLYH-04
 * @implements CC-RLYH-06
 */

import { Hono } from "hono";
import type { RelayDropRecorder } from "../discord/relay-health/drop-recorder.js";
import { buildRelayHealthSnapshot } from "../discord/relay-health/stall-snapshot.js";
import type { RelayStallRepo } from "../discord/relay-health/stall-repo.js";

export interface RelayHealthApiDeps {
  repo: RelayStallRepo;
  drops: Pick<RelayDropRecorder, "forSession" | "totals">;
  now?: () => number;
}

export function relayHealthRouter(deps: RelayHealthApiDeps): Hono {
  const app = new Hono();
  app.get("/relay-health", async (c) => {
    const nowSec = Math.floor((deps.now ?? Date.now)() / 1000);
    c.header("Cache-Control", "no-store");
    return c.json(await buildRelayHealthSnapshot({ repo: deps.repo, drops: deps.drops, nowSec }));
  });
  return app;
}
