import { beforeEach, describe, expect, it } from "vitest";
import type { DbPort } from "./port/types.js";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { makeFederationOutboxRepo } from "./federation-outbox-repo.js";

describe("FederationOutboxRepo", () => {
  let db: DbPort;

  beforeEach(async () => {
    db = makeTestDbPort().port;
  });

  it("delivers in seq order and deletes acked rows", async () => {
    const repo = makeFederationOutboxRepo(db, { maxRows: 100, ttlSec: 3600 }, () => 100);
    await repo.enqueue("site-a", { n: 1 });
    await repo.enqueue("site-a", { n: 2 });
    await repo.enqueue("site-b", { n: 99 });

    const pending = await repo.listPending("site-a", 0, 10);
    expect(pending.map((r) => JSON.parse(r.payload).n)).toEqual([1, 2]);
    expect(pending[0].seq).toBeLessThan(pending[1].seq);

    await repo.ackUpTo("site-a", pending[1].seq);
    expect(await repo.pendingCount("site-a")).toBe(0);
    // 他拠点のキューは影響を受けない。
    expect(await repo.pendingCount("site-b")).toBe(1);
  });

  it("drops oldest rows over maxRows and reports the dropped count", async () => {
    const repo = makeFederationOutboxRepo(db, { maxRows: 3, ttlSec: 3600 }, () => 100);
    for (let i = 1; i <= 3; i++) (await repo.enqueue("site-a", { n: i }));
    const result = await repo.enqueue("site-a", { n: 4 });
    expect(result.dropped).toBe(1);
    const remaining = (await repo.listPending("site-a", 0, 10)).map((r) => JSON.parse(r.payload).n);
    expect(remaining).toEqual([2, 3, 4]);
  });

  it("drops rows past the TTL", async () => {
    let now = 100;
    const repo = makeFederationOutboxRepo(db, { maxRows: 100, ttlSec: 50 }, () => now);
    await repo.enqueue("site-a", { n: 1 });
    now = 200; // 1 件目は TTL 超過
    const result = await repo.enqueue("site-a", { n: 2 });
    expect(result.dropped).toBe(1);
    expect((await repo.listPending("site-a", 0, 10)).map((r) => JSON.parse(r.payload).n)).toEqual([2]);
  });
});
