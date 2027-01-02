import { beforeEach, describe, expect, it } from "vitest";
import type { DbPort } from "./port/types.js";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { makeFederationPreservationRepo } from "./federation-preservation-repo.js";

describe("FederationPreservationRepo", () => {
  let db: DbPort;

  beforeEach(async () => {
    db = makeTestDbPort().port;
  });

  it("site inbox: 未処理は再処理対象、処理済みの再送は処理済みと分かる", async () => {
    const repo = makeFederationPreservationRepo(db, () => 100);
    expect(await repo.recordInbox(7, { type: "ingress", text: "hi" })).toEqual({ processed: false });
    // 処理前に落ちても行が残る。
    expect((await repo.listUnprocessedInbox(10)).map((r) => r.seq)).toEqual([7]);
    await repo.markInboxFailed(7, "boom");
    expect(await repo.recordInbox(7, { type: "ingress", text: "hi" })).toEqual({ processed: false });
    await repo.markInboxProcessed(7);
    expect(await repo.listUnprocessedInbox(10)).toEqual([]);
    // 本社の再送は重複処理しない。
    expect(await repo.recordInbox(7, { type: "ingress", text: "hi" })).toEqual({ processed: true });
  });

  it("site outbox: 結果が返るまで残り、同じ request_id の再登録で上書きされない", async () => {
    const repo = makeFederationPreservationRepo(db, () => 100);
    await repo.recordOutbox("req-1", "egress", { type: "egress-request", request_id: "req-1", text: "a" });
    await repo.recordOutbox("req-1", "egress", { type: "egress-request", request_id: "req-1", text: "b" });
    await repo.markOutboxUnknown("req-1", "link closed");
    const rows = await repo.listOutbox(10);
    expect(rows).toHaveLength(1);
    expect(rows[0].state).toBe("unknown");
    expect(JSON.parse(rows[0].frame).text).toBe("a");
    await repo.completeOutbox("req-1");
    expect(await repo.listOutbox(10)).toEqual([]);
  });

  it("hq receipts: 同じ依頼は 1 回だけ実行し、再送には保存した結果を返す", async () => {
    const repo = makeFederationPreservationRepo(db, () => 100);
    const payload = { type: "egress-request", request_id: "req-1", text: "hi" };
    expect(await repo.claimReceipt("site-a", "egress", "req-1", payload)).toEqual({ kind: "claimed" });
    // 実行中 (本社が落ちた場合も含む) の再送は再実行せず結果不明。
    expect(await repo.claimReceipt("site-a", "egress", "req-1", payload)).toEqual({ kind: "unknown" });
    await repo.completeReceipt("site-a", "egress", "req-1", { ok: true });
    const again = await repo.claimReceipt("site-a", "egress", "req-1", payload);
    expect(again.kind).toBe("completed");
    if (again.kind === "completed") expect(JSON.parse(again.result)).toEqual({ ok: true });
    // 同じ id で中身が違う依頼は実行しない。
    expect(await repo.claimReceipt("site-a", "egress", "req-1", { ...payload, text: "other" }))
      .toEqual({ kind: "conflict" });
    // 別拠点・別種別は独立。
    expect(await repo.claimReceipt("site-b", "egress", "req-1", payload)).toEqual({ kind: "claimed" });
    expect(await repo.claimReceipt("site-a", "mirror-open", "req-1", payload)).toEqual({ kind: "claimed" });
  });
});
