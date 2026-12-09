import { describe, expect, it } from "vitest";

import { makeTestDbPort } from "../../tests/helpers/db.js";
import { SessionsRepo } from "./sessions-repo.js";

async function seeded() {
  const { port } = makeTestDbPort();
  const repo = new SessionsRepo(port);
  await repo.insertSession({
    id: "s1", provider: "claude-code", repo_path: "/repo", repo_origin: null, branch: "main", host: "h",
    started_at: 1, last_seen_at: 1, transcript_path: null, metadata: JSON.stringify({ count: 0 }),
  });
  return repo;
}

describe("sessions repo over the database port", () => {
  it("commits the writes of one transaction together and rolls all of them back on failure", async () => {
    const repo = await seeded();
    await expect(repo.transaction(async (tx) => {
      await tx.patchSession("s1", { current_task: "half done" });
      await tx.appendEvent({ session_id: "s1", ts: 2, kind: "prompt", payload: {} });
      throw new Error("second step failed");
    })).rejects.toThrow("second step failed");
    expect((await repo.findSession("s1"))?.current_task).toBeNull();
    expect(await repo.countEvents("s1")).toBe(0);

    await repo.transaction(async (tx) => {
      await tx.patchSession("s1", { current_task: "done" });
      await tx.appendEvent({ session_id: "s1", ts: 3, kind: "prompt", payload: {} });
    });
    expect((await repo.findSession("s1"))?.current_task).toBe("done");
    expect(await repo.countEvents("s1")).toBe(1);
  });

  it("does not lose concurrent metadata updates, and the update has run once the call resolves", async () => {
    const repo = await seeded();
    let seen = -1;
    await Promise.all(Array.from({ length: 5 }, () => repo.updateMetadata("s1", (current) => {
      seen = Number(current.count);
      return { ...current, count: Number(current.count) + 1 };
    })));
    // 呼び出しが終わった時点で update は走り終えている (結果を変数に受けて後で読む使い方がある)。
    expect(seen).toBe(4);
    expect(JSON.parse((await repo.findSession("s1"))!.metadata!)).toEqual({ count: 5 });
  });

  it("counts websocket clients in one statement so concurrent connects get distinct counts", async () => {
    const repo = await seeded();
    const after = await Promise.all([repo.incrementWsClients("s1"), repo.incrementWsClients("s1"), repo.incrementWsClients("s1")]);
    expect([...after].sort()).toEqual([1, 2, 3]);
    expect(await repo.decrementWsClients("s1")).toBe(2);
    expect(await repo.incrementWsClients("missing")).toBe(0);
  });
});
