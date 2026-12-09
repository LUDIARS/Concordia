import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { CircuitBreakerRepository } from "./circuit-breaker-repo.js";
import { CircuitBreakerService } from "./circuit-breaker-service.js";
import { TARGET_WINDOW_MS, TRIGGER_WINDOW_MS, formatBreakerAlert } from "./circuit-breaker.js";

const target = { project_code: "Cf", target_key: "variant/1", session_id: "s1" };

function setup() {
  let now = 2 * TARGET_WINDOW_MS;
  const repo = new CircuitBreakerRepository(testDbPort(makeTestDb()));
  const postAlert = vi.fn(async (_text: string) => true);
  const isCostBlocked = vi.fn(() => false);
  const countManagedRuns = vi.fn(async () => 0);
  const ports = { now: () => now, isCostBlocked, countManagedRuns, postAlert,
    sessionLink: async () => "https://discord.com/channels/123/456/789" };
  return { service: new CircuitBreakerService(repo, ports), postAlert, isCostBlocked, countManagedRuns,
    restart: () => new CircuitBreakerService(repo, ports), advance: (ms: number) => { now += ms; } };
}

describe("autonomous loop breaker", () => {
  it("uses the existing global cost block to hold new starts", async () => {
    const { service, isCostBlocked } = setup();
    isCostBlocked.mockReturnValue(true);
    expect(await service.check("a", target)).toMatchObject({ breaker: { status: "OPEN", reason: "daily_cost_limit" } });
    expect(await service.report("a", "success", null)).toEqual({ error: "run_not_found" });
  });

  it("stops after three consecutive failures, persists OPEN, and resets the streak on successful evaluation", async () => {
    const { service, restart, advance } = setup();
    await service.recordFailure(target);
    await service.recordSuccess(target);
    await service.recordFailure(target);
    await service.recordFailure(target);
    expect(await service.snapshot()).toMatchObject({ status: "CLOSED", consecutive_failures: 2 });
    await service.recordFailure(target);
    advance(3 * TARGET_WINDOW_MS);
    expect(await restart().snapshot()).toMatchObject({ status: "OPEN", reason: "consecutive_failures", target });
    expect(await restart().reset()).toMatchObject({ status: "CLOSED", consecutive_failures: 0, reason: null });
  });

  it("scopes target counts to project and target and excludes starts outside the 30 minute window", async () => {
    const { service, advance } = setup();
    await service.check("expired", target);
    await service.report("expired", "success", null);
    advance(TARGET_WINDOW_MS);
    expect(await service.check("first", target)).toMatchObject({ breaker: { status: "CLOSED" } });
    expect(await service.check("other-project", { ...target, project_code: "Di" })).toMatchObject({ breaker: { status: "CLOSED" } });
    expect(await service.check("second", target)).toMatchObject({ breaker: { status: "CLOSED" } });
    expect(await service.check("third", target)).toMatchObject({ breaker: { reason: "target_oscillation" } });
  });

  it("counts active managed and external runs together and keeps reservations through reset", async () => {
    const { service, countManagedRuns } = setup();
    await service.configure({ concurrency_limit: 2 });
    countManagedRuns.mockResolvedValue(1);
    expect(await service.check("first", target)).toMatchObject({ breaker: { status: "CLOSED" } });
    const claim = vi.fn(async () => "claimed");
    expect(await service.admitManaged({ ...target, target_key: "variant/2" }, claim)).toBeNull();
    expect(claim).not.toHaveBeenCalled();
    expect(await service.snapshot()).toMatchObject({ reason: "concurrency_limit" });
    await service.reset();
    expect(await service.check("second", { ...target, target_key: "variant/2" })).toMatchObject({ breaker: { reason: "concurrency_limit" } });
    expect(await service.report("first", "success", null)).toMatchObject({ breaker: { status: "OPEN" } });
    await service.reset();
    expect(await service.admitManaged(target, claim)).toBe("claimed");
  });

  it("checks the trigger-rate window and counts each run once", async () => {
    const { service, advance } = setup();
    await service.configure({ trigger_rate_limit: 3 });
    await service.check("expired", target);
    await service.report("expired", "success", null);
    advance(TRIGGER_WINDOW_MS);
    for (const id of ["a", "b"]) {
      const runTarget = { ...target, target_key: id };
      expect(await service.check(id, runTarget)).toMatchObject({ breaker: { status: "CLOSED" } });
      expect(await service.check(id, runTarget)).toMatchObject({ breaker: { status: "CLOSED" } });
      expect(await service.check(id, target)).toEqual({ error: "run_id_conflict" });
      expect(await service.report(id, "failure", null)).toMatchObject({ breaker: { status: "CLOSED" } });
      expect(await service.report(id, "failure", null)).toMatchObject({ breaker: { status: "CLOSED" } });
    }
    expect(await service.check("c", { ...target, target_key: "c" })).toMatchObject({ breaker: { reason: "trigger_rate_limit" } });
  });

  it("reopens only after the configured cooldown and sends one alert per transition after a delivery retry", async () => {
    const { service, advance, postAlert } = setup();
    await service.configure({ cooldown_ms: 1_000 });
    await service.trip(target);
    await service.trip({ ...target, target_key: "duplicate" });
    postAlert.mockResolvedValueOnce(false);
    await service.flushAlerts();
    await Promise.all([service.flushAlerts(), service.flushAlerts()]);
    await service.flushAlerts();
    expect(postAlert).toHaveBeenCalledTimes(2);
    expect(postAlert).toHaveBeenLastCalledWith(expect.stringContaining("https://discord.com/channels/123/456/789"));
    advance(999);
    expect((await service.snapshot()).status).toBe("OPEN");
    advance(1);
    expect((await service.snapshot()).status).toBe("CLOSED");
  });

  it("keeps mention and arbitrary link syntax out of alert text", () => {
    expect(formatBreakerAlert("manual", { ...target, target_key: "<@123> @everyone", session_id: "<@456>" }, "https://example.org/@here"))
      .not.toMatch(/@|https:\/\//);
  });
});
