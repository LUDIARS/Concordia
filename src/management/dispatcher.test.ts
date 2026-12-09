import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { CircuitBreakerRepository } from "./circuit-breaker-repo.js";
import { CircuitBreakerService } from "./circuit-breaker-service.js";
import { ManagementDispatcher, type DispatchPorts } from "./dispatcher.js";
import { LAUNCH_CONFIRM_WINDOW_MS } from "./domain.js";
import { ManagementRepository } from "./repository.js";
import { ManagementService } from "./service.js";

async function setup(overrides: Partial<DispatchPorts> = {}) {
  const db = makeTestDb();
  const repo = new ManagementRepository(testDbPort(db));
  let sequence = 0;
  let now = 1_000_000;
  const breaker = new CircuitBreakerService(new CircuitBreakerRepository(testDbPort(db)), {
    now: () => now, isCostBlocked: overrides.isBlocked ?? (() => false), countManagedRuns: (tx) => new ManagementRepository(tx).countRunning(),
    postAlert: async () => false, sessionLink: async () => null,
  });
  const service = new ManagementService(repo, {
    now: () => now, id: () => `id-${++sequence}`, newToken: () => `t-${++sequence}`, hashToken: (t) => `h:${t}`,
    inject: vi.fn(), liveSessions: async () => [], departmentExists: async () => true,
  }, breaker);
  const { token } = await service.createMission({
    name: "CDGD", project_codes: ["Cf"], goal: "g", allowed_kinds: ["discussion"], max_open_requests: 5,
  });
  const mission = await service.authenticate(token);
  const seq = (await service.ingestEvent({ event_key: "c1", source: "cf", kind: "comment", project_code: "Cf", origin: "human", summary: "s" })).event.seq;
  const request = (await service.submitRequest(mission, {
    request_key: "r1", kind: "discussion", project_code: "Cf", target_key: "variant/1",
    purpose: "p", completion_criteria: "c", evidence_seqs: [seq], rationale: "r",
  })).request;
  const sessions = new Map<string, { id: string; ended: boolean }>();
  const ports: DispatchPorts = {
    now: () => now,
    id: () => `spawn-${++sequence}`,
    isBlocked: () => false,
    launch: vi.fn(async () => ({ ok: true as const })),
    findSessionBySpawnId: async (spawnId) => sessions.get(spawnId) ?? null,
    isSessionEnded: async (id) => [...sessions.values()].find((s) => s.id === id)?.ended ?? null,
    logError: vi.fn(),
    ...overrides,
  };
  const dispatcher = new ManagementDispatcher(service, ports, breaker);
  return { repo, service, mission, request, ports, dispatcher, sessions, breaker, advance: (ms: number) => { now += ms; } };
}

describe("ManagementDispatcher (CC-MGMT-04)", () => {
  it("persists the spawn id before launching and confirms the session by it", async () => {
    const { dispatcher, repo, request, ports, sessions } = await setup();
    await dispatcher.tick();
    await dispatcher.tick();
    await dispatcher.stop();
    expect(ports.launch).toHaveBeenCalledTimes(1);
    const launching = (await repo.findRequest(request.id))!;
    expect(launching.state).toBe("launching");
    expect(launching.spawn_id).toBeTruthy();
    sessions.set(launching.spawn_id!, { id: "sess-9", ended: false });
    await dispatcher.reconcileLaunches();
    expect(await repo.findRequest(request.id)).toMatchObject({ state: "dispatched", session_id: "sess-9" });
  });

  it("treats a thrown launch as unknown and keeps the same spawn id (CC-MGMT-INV-03)", async () => {
    const { dispatcher, repo, request, sessions } = await setup({ launch: vi.fn(async () => { throw new Error("lost ack"); }) });
    await dispatcher.tick();
    await dispatcher.stop();
    const unknown = (await repo.findRequest(request.id))!;
    expect(unknown.state).toBe("launch_unknown");
    sessions.set(unknown.spawn_id!, { id: "sess-late", ended: false });
    await dispatcher.reconcileLaunches();
    expect(await repo.findRequest(request.id)).toMatchObject({ state: "dispatched", spawn_id: unknown.spawn_id });
  });

  it("fails only after the confirmation window passes without a session", async () => {
    const { dispatcher, repo, request, advance } = await setup();
    await dispatcher.tick();
    await dispatcher.stop();
    await dispatcher.reconcileLaunches();
    expect((await repo.findRequest(request.id))!.state).toBe("launching");
    advance(LAUNCH_CONFIRM_WINDOW_MS + 1);
    await dispatcher.reconcileLaunches();
    expect((await repo.findRequest(request.id))!.state).toBe("launch_failed");
  });

  it("records a known launch failure without retrying", async () => {
    const launch = vi.fn(async () => ({ ok: false as const, error: "no checkout" }));
    const { dispatcher, repo, request, breaker } = await setup({ launch });
    await dispatcher.tick();
    await new Promise((resolve) => setTimeout(resolve, 0));
    await dispatcher.tick();
    await dispatcher.stop();
    expect(launch).toHaveBeenCalledTimes(1);
    expect(await repo.findRequest(request.id)).toMatchObject({ state: "launch_failed", error: "no checkout" });
    expect((await breaker.snapshot()).consecutive_failures).toBe(1);
  });

  it("holds queued requests while cost is blocked or the mission is stopped", async () => {
    const blocked = await setup({ isBlocked: () => true });
    await blocked.dispatcher.tick();
    await blocked.dispatcher.stop();
    expect(blocked.ports.launch).not.toHaveBeenCalled();
    expect(await blocked.breaker.snapshot()).toMatchObject({ status: "OPEN", reason: "daily_cost_limit" });

    const stopped = await setup();
    await stopped.service.setMissionStatus(stopped.mission.id, "stopped");
    await stopped.dispatcher.tick();
    await stopped.dispatcher.stop();
    expect(stopped.ports.launch).not.toHaveBeenCalled();
    expect((await stopped.repo.findRequest(stopped.request.id))!.state).toBe("queued");
  });

  it("holds both new intake and queued launches while manually OPEN", async () => {
    const { breaker, dispatcher, mission, ports, repo, request, service } = await setup();
    await breaker.trip(null);
    await dispatcher.tick();
    await dispatcher.stop();
    expect(ports.launch).not.toHaveBeenCalled();
    expect((await repo.findRequest(request.id))?.state).toBe("queued");
    await expect(service.submitRequest(mission, { ...request, request_key: "new" })).rejects.toThrow(expect.objectContaining({ code: "circuit_breaker_open" }));
    expect((await service.submitRequest(mission, request as unknown as Record<string, unknown>)).created).toBe(false);
  });

  it("marks execution_finished when the assignee ends, without calling it accepted", async () => {
    const { dispatcher, repo, request, sessions } = await setup();
    await repo.transition(request, { state: "dispatched", session_id: "sess-1" }, 1);
    sessions.set("x", { id: "sess-1", ended: true });
    await dispatcher.observeFinished();
    expect((await repo.findRequest(request.id))!.state).toBe("execution_finished");
  });
});
