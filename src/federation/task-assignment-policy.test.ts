import { describe, expect, it } from "vitest";
import {
  decideResult,
  expireLease,
  grantLease,
  newAssignmentRecord,
  renewLease,
  runnerIneligibility,
  selectRunner,
  TASK_LEASE_MS,
  TASK_MAX_ATTEMPTS,
  type AssignableTask,
  type AssignmentRecord,
  type RunnerCapability,
} from "./task-assignment-policy.js";

const task: AssignableTask = {
  taskId: "t1",
  stage: "review",
  contract: "org-key",
  project: "concordia",
  provider: "claude",
  dataClass: "internal",
  untrustedInput: false,
};

function runner(overrides: Partial<RunnerCapability> = {}): RunnerCapability {
  return {
    runnerId: "r-a",
    kind: "personal",
    connected: true,
    active: 0,
    capacity: 2,
    providers: ["claude"],
    projects: ["concordia"],
    contracts: ["org-key"],
    dataClassMax: "confidential",
    ...overrides,
  };
}

describe("runner eligibility (SPEC-FED-TASK-ASSIGN)", () => {
  it("accepts a runner that matches every condition", () => {
    expect(runnerIneligibility(task, runner())).toBeNull();
  });

  it.each([
    [{ connected: false }, "disconnected"],
    [{ active: 2 }, "full"],
    [{ contracts: [] }, "contract"],
    [{ providers: ["codex"] }, "provider"],
    [{ projects: ["other"] }, "project"],
    [{ dataClassMax: "public" as const }, "data-class"],
  ] as const)("refuses %o as %s", (overrides, reason) => {
    expect(runnerIneligibility(task, runner(overrides))).toBe(reason);
  });

  it("sends untrusted input only to an org-dedicated runner (CC-TASK-INV-06)", () => {
    const untrusted = { ...task, untrustedInput: true };
    expect(runnerIneligibility(untrusted, runner())).toBe("untrusted-needs-dedicated");
    expect(runnerIneligibility(untrusted, runner({ kind: "org-dedicated" }))).toBeNull();
  });

  it("refuses a data class above the runner's ceiling (CC-TASK-INV-07)", () => {
    expect(runnerIneligibility({ ...task, dataClass: "personal-data" }, runner({ dataClassMax: "customer-data" }))).toBe("data-class");
    expect(runnerIneligibility({ ...task, dataClass: "customer-data" }, runner({ dataClassMax: "customer-data" }))).toBeNull();
  });
});

describe("runner selection (CC-TASK-INV-08)", () => {
  it("picks the least busy eligible runner, then the smallest id", () => {
    const runners = [
      runner({ runnerId: "r-c", active: 1 }),
      runner({ runnerId: "r-b", active: 0 }),
      runner({ runnerId: "r-a", active: 0 }),
      runner({ runnerId: "r-0", active: 0, connected: false }),
    ];
    expect(selectRunner(task, runners)?.runnerId).toBe("r-a");
    expect(selectRunner(task, [...runners].reverse())?.runnerId).toBe("r-a");
  });

  it("returns null when no runner can take the task", () => {
    expect(selectRunner(task, [runner({ contracts: [] })])).toBeNull();
    expect(selectRunner(task, [])).toBeNull();
  });
});

describe("lease and result (CC-TASK-INV-03〜05)", () => {
  const now = 1_000_000;

  function leased(): AssignmentRecord {
    const granted = grantLease(newAssignmentRecord("t1"), { assignmentId: "as-1", runnerId: "r-a", now });
    if (!granted) throw new Error("grant failed");
    return granted;
  }

  it("grants only from the queue and counts attempts", () => {
    const record = leased();
    expect(record).toMatchObject({ state: "leased", assignmentId: "as-1", runnerId: "r-a", leaseExpiresAt: now + TASK_LEASE_MS, attempts: 1 });
    expect(grantLease(record, { assignmentId: "as-2", runnerId: "r-b", now })).toBeNull();
  });

  it("renews only for the holder within the lease", () => {
    const record = leased();
    expect(renewLease(record, { assignmentId: "as-1", runnerId: "r-a", now: now + 10 })?.leaseExpiresAt).toBe(now + 10 + TASK_LEASE_MS);
    expect(renewLease(record, { assignmentId: "as-1", runnerId: "r-b", now: now + 10 })).toBeNull();
    expect(renewLease(record, { assignmentId: "as-x", runnerId: "r-a", now: now + 10 })).toBeNull();
    expect(renewLease(record, { assignmentId: "as-1", runnerId: "r-a", now: now + TASK_LEASE_MS })).toBeNull();
  });

  it("accepts a result from the holder and treats a resend as a duplicate", () => {
    const record = leased();
    const first = decideResult(record, { assignmentId: "as-1", runnerId: "r-a", now: now + 10, result: { kind: "outcome", outcome: "done" } });
    expect(first.accepted && !first.duplicate).toBe(true);
    if (!first.accepted || first.duplicate) return;
    expect(first.next.state).toBe("done");
    const resend = decideResult(first.next, { assignmentId: "as-1", runnerId: "r-a", now: now + 20, result: { kind: "outcome", outcome: "done" } });
    expect(resend).toEqual({ accepted: true, duplicate: true });
    const impostor = decideResult(first.next, { assignmentId: "as-1", runnerId: "r-b", now: now + 20, result: { kind: "outcome", outcome: "done" } });
    expect(impostor).toEqual({ accepted: false, reason: "not-holder" });
  });

  it("rejects results from another runner, another lease, or after expiry", () => {
    const record = leased();
    const outcome = { kind: "outcome", outcome: "done" } as const;
    expect(decideResult(record, { assignmentId: "as-1", runnerId: "r-b", now, result: outcome })).toEqual({ accepted: false, reason: "not-holder" });
    expect(decideResult(record, { assignmentId: "as-9", runnerId: "r-a", now, result: outcome })).toEqual({ accepted: false, reason: "unknown-assignment" });
    expect(decideResult(record, { assignmentId: "as-1", runnerId: "r-a", now: now + TASK_LEASE_MS, result: outcome })).toEqual({ accepted: false, reason: "expired" });
    const expired = expireLease(record, now + TASK_LEASE_MS);
    expect(decideResult(expired, { assignmentId: "as-1", runnerId: "r-a", now: now + TASK_LEASE_MS, result: outcome })).toEqual({ accepted: false, reason: "expired" });
  });

  it("maps verdicts to the next state by rule", () => {
    const cases = [
      ["proceed", "queued"],
      ["already-done", "done"],
      ["needs-human", "needs-human"],
      ["reject", "rejected"],
    ] as const;
    for (const [verdict, state] of cases) {
      const decision = decideResult(leased(), { assignmentId: "as-1", runnerId: "r-a", now, result: { kind: "verdict", verdict } });
      expect(decision.accepted && !decision.duplicate && decision.next.state, verdict).toBe(state);
    }
    const proceeded = decideResult(leased(), { assignmentId: "as-1", runnerId: "r-a", now, result: { kind: "verdict", verdict: "proceed" } });
    if (proceeded.accepted && !proceeded.duplicate) expect(proceeded.next.attempts).toBe(0);
  });

  it("requeues an expired or declined lease, and fails after the attempt limit", () => {
    let record = newAssignmentRecord("t1");
    for (let attempt = 1; attempt <= TASK_MAX_ATTEMPTS; attempt += 1) {
      const granted = grantLease(record, { assignmentId: `as-${attempt}`, runnerId: "r-a", now });
      if (!granted) throw new Error("grant failed");
      record = expireLease(granted, now + TASK_LEASE_MS);
      expect(record.state).toBe(attempt < TASK_MAX_ATTEMPTS ? "queued" : "failed");
      expect(record.leaseExpiresAt).toBeNull();
    }
    const declined = decideResult(leased(), { assignmentId: "as-1", runnerId: "r-a", now, result: { kind: "outcome", outcome: "declined" } });
    expect(declined.accepted && !declined.duplicate && declined.next.state).toBe("queued");
  });

  it("leaves a live lease untouched on expiry sweep", () => {
    const record = leased();
    expect(expireLease(record, now + TASK_LEASE_MS - 1)).toBe(record);
  });
});
