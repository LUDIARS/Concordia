import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { OwnerTicketsRepo } from "../db/owner-tickets-repo.js";
import {
  InvalidOwnerTicketInputError,
  OWNER_TICKET_UNAVAILABLE_ERROR,
  OwnerTicketNotFoundError,
  OwnerTicketUnavailableError,
} from "./owner-ticket.js";
import { OwnerTicketService, type OwnerTicketsStore } from "./owner-ticket-service.js";

describe("OwnerTicketService (CC-UL-INV-02/04/10)", () => {
  it("受け入れ条件 1: 同じ提案・同じ request_id で 2 回呼んでも同時実行でも券は 1 枚だけ", async () => {
    const db = makeTestDb();
    const port = testDbPort(db);
    const service = new OwnerTicketService(new OwnerTicketsRepo(port));

    const input = {
      issuedVia: "web-instruction" as const,
      evidence: "admin-token" as const,
      issuedBy: "owner",
      proposalId: "prop-idem",
      requestId: "req-idem",
      project: "Concordia",
    };

    const [a, b, c] = await Promise.all([
      service.issueAndConsume(input),
      service.issueAndConsume(input),
      service.issueAndConsume(input),
    ]);
    expect(new Set([a.ticket.id, b.ticket.id, c.ticket.id]).size).toBe(1);
    expect([a, b, c].filter((r) => r.created)).toHaveLength(1);

    const again = await service.issueAndConsume(input);
    expect(again.created).toBe(false);
    expect(again.ticket.id).toBe(a.ticket.id);
    expect(await service.list({ proposalId: "prop-idem" })).toHaveLength(1);
  });

  it("入口と証拠の組み合わせが不正なら保存前に InvalidOwnerTicketInputError で拒否する", async () => {
    const db = makeTestDb();
    const service = new OwnerTicketService(new OwnerTicketsRepo(testDbPort(db)));
    await expect(service.issueAndConsume({
      issuedVia: "widget-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "prop-bad",
      requestId: "req-bad",
    })).rejects.toThrow(InvalidOwnerTicketInputError);
    expect(await service.list()).toEqual([]);
  });

  it("受け入れ条件 2: 使用済みの券 ID で 2 回目の起動 (逐次・同時・別サービスインスタンス) は起動せず最初の結果を返す", async () => {
    const db = makeTestDb();
    const port = testDbPort(db);
    const repo = new OwnerTicketsRepo(port);
    const service = new OwnerTicketService(repo);

    const { ticket } = await service.issueAndConsume({
      issuedVia: "card-approval",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "prop-launch",
      requestId: "req-launch",
      project: "Concordia",
    });

    let releaseFirstLaunch!: () => void;
    const gate = new Promise<void>((resolve) => {
      releaseFirstLaunch = resolve;
    });

    const launchFn = vi.fn(async ({ origin, ticket: passed }) => {
      expect(origin).toBe("self");
      expect(passed.id).toBe(ticket.id);
      await gate;
      return { launchedSessionId: "sess-first-001", result: { ok: true, tag: "first" } };
    });

    // 同時実行 (Promise.all): 起動関数は 1 回だけ呼ばれ、2 つ目は replayed: true で最初の結果を返す。
    const p1 = service.launchWithTicket(ticket.id, launchFn);
    const p2 = service.launchWithTicket(ticket.id, launchFn);
    releaseFirstLaunch();
    const [r1, r2] = await Promise.all([p1, p2]);

    expect(launchFn).toHaveBeenCalledTimes(1);
    expect(r1.replayed).toBe(false);
    expect(r1.origin).toBe("self");
    expect(r1.launchedSessionId).toBe("sess-first-001");
    expect(r1.result).toEqual({ ok: true, tag: "first" });

    expect(r2.replayed).toBe(true);
    expect(r2.origin).toBe("self");
    expect(r2.launchedSessionId).toBe("sess-first-001");
    expect(r2.result).toEqual({ ok: true, tag: "first" });

    // 逐次の 2 回目: 起動関数は呼ばれない。
    const launchFn2 = vi.fn(async () => ({ launchedSessionId: "sess-should-not-run" }));
    const sequential = await service.launchWithTicket(ticket.id, launchFn2);
    expect(launchFn2).not.toHaveBeenCalled();
    expect(sequential.replayed).toBe(true);
    expect(sequential.launchedSessionId).toBe("sess-first-001");
    expect(sequential.result).toEqual({ ok: true, tag: "first" });

    // 再起動を模した別サービスインスタンス: DB の launched_session_id を見て起動せず最初の結果を返す。
    const restartedService = new OwnerTicketService(new OwnerTicketsRepo(port));
    const launchFn3 = vi.fn(async () => ({ launchedSessionId: "sess-after-restart" }));
    const afterRestart = await restartedService.launchWithTicket(ticket.id, launchFn3);
    expect(launchFn3).not.toHaveBeenCalled();
    expect(afterRestart.replayed).toBe(true);
    expect(afterRestart.origin).toBe("self");
    expect(afterRestart.launchedSessionId).toBe("sess-first-001");
    expect(afterRestart.ticket.launched_session_id).toBe("sess-first-001");
  });

  it("存在しない券 ID や不正形式の券 ID は OwnerTicketNotFoundError で断り起動しない", async () => {
    const db = makeTestDb();
    const service = new OwnerTicketService(new OwnerTicketsRepo(testDbPort(db)));
    const launchFn = vi.fn();

    await expect(service.launchWithTicket("ot_missing_0001", launchFn)).rejects.toThrow(OwnerTicketNotFoundError);
    await expect(service.launchWithTicket("not-a-ticket-id", launchFn)).rejects.toThrow(OwnerTicketNotFoundError);
    await expect(service.launchWithTicket("", launchFn)).rejects.toThrow(OwnerTicketNotFoundError);
    expect(launchFn).not.toHaveBeenCalled();
  });

  it("受け入れ条件 3: 保存先を読めない・書けないときは owner_ticket_unavailable で断り、起動しない", async () => {
    const brokenStore: OwnerTicketsStore = {
      async issueAndConsume() {
        throw new OwnerTicketUnavailableError("write failed");
      },
      async findById() {
        throw new OwnerTicketUnavailableError("read failed");
      },
      async recordLaunchedSession() {
        throw new OwnerTicketUnavailableError("update failed");
      },
      async list() {
        throw new OwnerTicketUnavailableError("list failed");
      },
    };
    const service = new OwnerTicketService(brokenStore);
    const launchFn = vi.fn();

    await expect(service.issueAndConsume({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "p-1",
      requestId: "r-1",
    })).rejects.toSatisfy(
      (err: unknown) => err instanceof OwnerTicketUnavailableError && err.code === OWNER_TICKET_UNAVAILABLE_ERROR,
    );

    await expect(service.launchWithTicket("ot_12345678", launchFn)).rejects.toSatisfy(
      (err: unknown) => err instanceof OwnerTicketUnavailableError && err.code === OWNER_TICKET_UNAVAILABLE_ERROR,
    );
    expect(launchFn).not.toHaveBeenCalled();

    // 実 SQLite を閉じた状態でも owner_ticket_unavailable で断り起動しない。
    const db = makeTestDb();
    const port = testDbPort(db);
    const realService = new OwnerTicketService(new OwnerTicketsRepo(port));
    const { ticket } = await realService.issueAndConsume({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "p-closed",
      requestId: "r-closed",
    });
    await port.close();
    await expect(realService.launchWithTicket(ticket.id, launchFn)).rejects.toSatisfy(
      (err: unknown) => err instanceof OwnerTicketUnavailableError && err.code === OWNER_TICKET_UNAVAILABLE_ERROR,
    );
    expect(launchFn).not.toHaveBeenCalled();
  });
});
