import { describe, it, expect, beforeEach } from "vitest";
import type { SessionsRepo } from "../src/db/sessions-repo.js";
import { makeTestApp } from "./helpers/test-app.js";

async function makeApp() {
  return await makeTestApp({ rng: () => 0.99 });
}

async function startSession(repo: SessionsRepo, id: string) {
  await repo.insertSession({
    id,
    provider: "claude-code",
    repo_path: "/abs/Concordia",
    repo_origin: "github:LUDIARS/Concordia",
    branch: "main",
    host: "h",
    started_at: 1,
    last_seen_at: Math.floor(Date.now() / 1000),
    transcript_path: null,
    metadata: null,
  });
}

describe("/v1/monitor", () => {
  let env: Awaited<ReturnType<typeof makeApp>>;
  beforeEach(async () => { env = await makeApp(); });

  it("includes the last user prompt summary on active sessions", async () => {
    await startSession(env.repo, "sess-a");
    await env.repo.appendEvent({ session_id: "sess-a", ts: 10, kind: "prompt", payload: { summary: "first request" } });
    await env.repo.appendEvent({ session_id: "sess-a", ts: 20, kind: "edit", payload: { file: "x" } });
    await env.repo.appendEvent({ session_id: "sess-a", ts: 30, kind: "prompt", payload: { summary: "latest request" } });

    const r = await env.app.request("/v1/monitor");
    expect(r.status).toBe(200);
    const body = await r.json() as any;
    expect(body.active.find((s: any) => s.id === "sess-a")?.last_user_message).toBe("latest request");
  });
});
