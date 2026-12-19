import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import type { DbQueryable } from "./port/types.js";
import { OwnerTicketsRepo } from "./owner-tickets-repo.js";
import {
  normalizeIssueOwnerTicketInput,
  OWNER_TICKET_UNAVAILABLE_ERROR,
  OwnerTicketUnavailableError,
} from "../personal-contract/owner-ticket.js";

describe("OwnerTicketsRepo (CC-UL-INV-04/10)", () => {
  it("同じ提案・同じ request_id で 2 回呼んでも同時実行 (Promise.all) でも券は 1 枚だけ", async () => {
    const db = makeTestDb();
    const port = testDbPort(db);
    const repo = new OwnerTicketsRepo(port);

    const input = normalizeIssueOwnerTicketInput({
      issuedVia: "card-approval",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "proposal-1",
      requestId: "req-1",
      project: "Concordia",
      nowMs: 1_700_000_001_000,
    });

    const first = await repo.issueAndConsume(input);
    const second = await repo.issueAndConsume(input);
    expect(first.created).toBe(true);
    expect(second.created).toBe(false);
    expect(second.ticket).toEqual(first.ticket);
    expect(first.ticket.consumed_at).toBe(first.ticket.issued_at);
    expect(first.ticket.launched_session_id).toBeNull();

    const concurrentInput = normalizeIssueOwnerTicketInput({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "proposal-concurrent",
      requestId: "req-concurrent",
      project: "Concordia",
      nowMs: 1_700_000_002_000,
    });

    const parallel = await Promise.all(
      Array.from({ length: 5 }, () => repo.issueAndConsume(concurrentInput)),
    );
    const ids = new Set(parallel.map((r) => r.ticket.id));
    expect(ids.size).toBe(1);
    expect(parallel.filter((r) => r.created)).toHaveLength(1);
    expect(parallel.filter((r) => !r.created)).toHaveLength(4);

    const listed = await repo.list({ proposalId: "proposal-concurrent" });
    expect(listed).toHaveLength(1);
    expect(listed[0]?.id).toBe(parallel[0]?.ticket.id);
  });

  it("呼び出し側の DbTransaction の中で動き、外側の rollback と一緒に巻き戻る", async () => {
    const db = makeTestDb();
    const port = testDbPort(db);
    const repo = new OwnerTicketsRepo(port);

    const rolledBackInput = normalizeIssueOwnerTicketInput({
      issuedVia: "card-approval",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "proposal-rollback",
      requestId: "req-rollback",
      nowMs: 1_700_000_003_000,
    });

    await expect(
      port.transaction(async (tx) => {
        const res = await repo.issueAndConsume(rolledBackInput, tx);
        expect(res.created).toBe(true);
        throw new Error("simulated approval failure");
      }, { mode: "write" }),
    ).rejects.toThrow("simulated approval failure");

    expect(await repo.findByProposalRequest("proposal-rollback", "req-rollback")).toBeNull();

    const committedInput = normalizeIssueOwnerTicketInput({
      issuedVia: "card-approval",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "proposal-commit",
      requestId: "req-commit",
      nowMs: 1_700_000_004_000,
    });

    const committed = await port.transaction(async (tx) => {
      return repo.issueAndConsume(committedInput, tx);
    }, { mode: "write" });

    expect(await repo.findById(committed.ticket.id)).toEqual(committed.ticket);
  });

  it("recordLaunchedSession は最初の 1 回だけ記録し、list は issued_at DESC, id DESC で返す", async () => {
    const db = makeTestDb();
    const port = testDbPort(db);
    let seq = 0;
    const repo = new OwnerTicketsRepo(port, {
      generateId: () => `ot_0000000${++seq}`,
    });

    const t1 = (await repo.issueAndConsume(normalizeIssueOwnerTicketInput({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "p-1",
      requestId: "r-1",
      nowMs: 1000,
    }))).ticket;
    const t2 = (await repo.issueAndConsume(normalizeIssueOwnerTicketInput({
      issuedVia: "widget-instruction",
      evidence: "widget-caller+owner-device",
      issuedBy: "owner",
      proposalId: "p-1",
      requestId: "r-2",
      nowMs: 1000,
    }))).ticket;
    const t3 = (await repo.issueAndConsume(normalizeIssueOwnerTicketInput({
      issuedVia: "card-approval",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "p-2",
      requestId: "r-3",
      nowMs: 2000,
    }))).ticket;

    const updated1 = await repo.recordLaunchedSession(t1.id, "session-first");
    expect(updated1?.launched_session_id).toBe("session-first");
    const updated2 = await repo.recordLaunchedSession(t1.id, "session-second");
    expect(updated2?.launched_session_id).toBe("session-first");
    expect(await repo.recordLaunchedSession("ot_nonexistent1", "session-x")).toBeNull();

    const all = await repo.list();
    expect(all.map((row) => row.id)).toEqual([t3.id, t2.id, t1.id]);

    const paged = await repo.list({ limit: 1, offset: 1 });
    expect(paged.map((row) => row.id)).toEqual([t2.id]);

    const filtered = await repo.list({ proposalId: "p-1" });
    expect(filtered.map((row) => row.id)).toEqual([t2.id, t1.id]);
  });

  it("DB 読み書き失敗時はすべて OwnerTicketUnavailableError (owner_ticket_unavailable) を投げる", async () => {
    const failingDb: DbQueryable = {
      kind: "sqlite",
      async query() {
        throw new Error("disk I/O error");
      },
      async exec() {
        throw new Error("disk I/O error");
      },
    };
    const repo = new OwnerTicketsRepo(failingDb);
    const input = normalizeIssueOwnerTicketInput({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "p-err",
      requestId: "r-err",
      nowMs: 1000,
    });

    for (const op of [
      () => repo.issueAndConsume(input),
      () => repo.findById("ot_12345678"),
      () => repo.findByProposalRequest("p-err", "r-err"),
      () => repo.recordLaunchedSession("ot_12345678", "sess-1"),
      () => repo.list(),
    ]) {
      await expect(op()).rejects.toSatisfy(
        (err: unknown) => err instanceof OwnerTicketUnavailableError && err.code === OWNER_TICKET_UNAVAILABLE_ERROR,
      );
    }

    const db = makeTestDb();
    const port = testDbPort(db);
    await port.close();
    const closedRepo = new OwnerTicketsRepo(port);
    await expect(closedRepo.issueAndConsume(input)).rejects.toThrow(OwnerTicketUnavailableError);
    await expect(closedRepo.list()).rejects.toThrow(OwnerTicketUnavailableError);
  });
});
