import { describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { parentReceivedRunTerminal } from "./delegation-parent-notice.js";
import { SessionsRepo } from "./sessions-repo.js";

describe("parentReceivedRunTerminal", () => {
  it("finds the run's status inject in the parent's events only", async () => {
    const { port } = makeTestDbPort();
    const sessions = new SessionsRepo(port);
    for (const id of ["parent", "other"]) {
      await sessions.insertSession({ id, provider: "claude-code", repo_path: "/repo", repo_origin: null, branch: "main",
        host: "test", started_at: 1, last_seen_at: 1, transcript_path: null, metadata: null });
    }
    await sessions.appendEvent({ session_id: "parent", ts: 2, kind: "inject", payload: { source: "delegation:run-1:status" } });
    await sessions.appendEvent({ session_id: "other", ts: 2, kind: "inject", payload: { source: "delegation:run-2:status" } });
    await sessions.appendEvent({ session_id: "parent", ts: 3, kind: "note", payload: { source: "delegation:run-3:status" } });

    expect(await parentReceivedRunTerminal(port, "parent", "run-1")).toBe(true);
    expect(await parentReceivedRunTerminal(port, "parent", "run-2")).toBe(false);
    expect(await parentReceivedRunTerminal(port, "parent", "run-3")).toBe(false);
    expect(await parentReceivedRunTerminal(port, "missing", "run-1")).toBe(false);
  });
});
