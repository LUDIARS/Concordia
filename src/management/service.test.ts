import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { ManagementRepository } from "./repository.js";
import { ManagementError, ManagementService, type ManagementPorts } from "./service.js";

async function setup(overrides: Partial<ManagementPorts> = {}) {
  const repo = new ManagementRepository(testDbPort(makeTestDb()));
  let sequence = 0;
  let now = Date.UTC(2026, 9, 1, 3, 0, 0);
  const ports: ManagementPorts = {
    now: () => now,
    id: () => `id-${++sequence}`,
    newToken: () => `token-${++sequence}`,
    hashToken: (token) => `hash:${token}`,
    inject: vi.fn(),
    liveSessions: async () => [],
    departmentExists: async (id) => id === "dept-cdgd",
    ...overrides,
  };
  const service = new ManagementService(repo, ports);
  const { mission, token } = await service.createMission({
    name: "CDGD", department_id: "dept-cdgd", project_codes: ["Cf"], goal: "試遊の意見を改善へつなぐ",
    allowed_kinds: ["discussion"], human_gate_kinds: ["spec_change"], requires_effect_check: true,
    max_open_requests: 2, daily_request_limit: 5,
  });
  const human = async (key: string, target = "variant/1") => (await service.ingestEvent({
    event_key: key, source: "cf", kind: "comment", project_code: "Cf", target_key: target, origin: "human", summary: "操作が重い",
  })).event;
  const request = async (key: string, seqs: number[], extra: Record<string, unknown> = {}) => service.submitRequest(
    await service.authenticate(token),
    { request_key: key, kind: "discussion", project_code: "Cf", target_key: "variant/1", purpose: "原因を議論する",
      completion_criteria: "原因候補と次の試行が出る", evidence_seqs: seqs, rationale: "未議論の意見", ...extra },
  );
  return { repo, ports, service, mission, token, human, request, advance: (ms: number) => { now += ms; } };
}

async function codeOf(fn: () => unknown): Promise<string> {
  try { await fn(); } catch (error) { return error instanceof ManagementError ? error.code : String(error); }
  return "no-error";
}

describe("missions (CC-MGMT-01)", () => {
  it("stores only the token hash and authenticates by it", async () => {
    const { service, mission, token, repo } = await setup();
    expect((await repo.findMission(mission.id))?.token_hash).toBe(`hash:${token}`);
    expect((await service.authenticate(token)).id).toBe(mission.id);
    expect(await codeOf(() => service.authenticate("wrong"))).toBe("unauthorized");
    expect(await codeOf(() => service.authenticate(null))).toBe("unauthorized");
  });

  it("invalidates the old token on rotation", async () => {
    const { service, mission, token } = await setup();
    const rotated = await service.rotateToken(mission.id);
    expect(await codeOf(() => service.authenticate(token))).toBe("unauthorized");
    expect((await service.authenticate(rotated.token)).id).toBe(mission.id);
  });

  it("rejects an unknown department", async () => {
    const { service } = await setup();
    expect(await codeOf(() => service.createMission({ name: "x", department_id: "nope", project_codes: ["Cf"], goal: "g", allowed_kinds: ["a1"] })))
      .toBe("department_not_found");
  });
});

describe("events and changes (CC-MGMT-02)", () => {
  it("is idempotent per event_key and rejects a changed payload", async () => {
    const { service } = await setup();
    const body = { event_key: "cf:c1", source: "cf", kind: "comment", project_code: "Cf", origin: "human", summary: "a" };
    expect((await service.ingestEvent(body)).created).toBe(true);
    expect((await service.ingestEvent(body)).created).toBe(false);
    expect(await codeOf(() => service.ingestEvent({ ...body, summary: "b" }))).toBe("event_key_conflict");
    expect(await codeOf(() => service.ingestEvent({ ...body, event_key: "x", source: "cc" }))).toBe("reserved_source");
  });

  it("returns only the mission's projects and reports sources", async () => {
    const { service, mission, human } = await setup();
    await human("c1");
    await service.ingestEvent({ event_key: "kd", source: "cf", kind: "comment", project_code: "KD", origin: "human", summary: "x" });
    const changes = await service.changes((await service.repo.findMission(mission.id))!, null, 100);
    expect(changes.events.map((e) => e.project_code)).toEqual(["Cf"]);
    expect(changes.sources.map((s) => s.source)).toEqual(["cf"]);
  });
});

describe("requests (CC-MGMT-04)", () => {
  it("accepts once per request_key and conflicts on changed content", async () => {
    const { request, human } = await setup();
    const seq = (await human("c1")).seq;
    const first = await request("r1", [seq]);
    expect(first).toMatchObject({ created: true, request: { state: "queued" } });
    expect((await request("r1", [seq])).request.id).toBe(first.request.id);
    expect(await codeOf(() => request("r1", [seq], { purpose: "別の目的" }))).toBe("request_key_conflict");
  });

  it("attaches a second request on the same target and injects into a dispatched assignee", async () => {
    const { request, human, repo, ports } = await setup();
    const parent = (await request("r1", [(await human("c1")).seq])).request;
    await repo.transition(parent, { state: "dispatched", session_id: "sess-1" }, 1);
    const child = (await request("r2", [(await human("c2")).seq])).request;
    expect(child).toMatchObject({ state: "attached", attached_to: parent.id, session_id: "sess-1" });
    expect(ports.inject).toHaveBeenCalledWith("sess-1", expect.stringContaining("r2"));
  });

  it("refuses AI-only evidence and records a decision for accepted requests", async () => {
    const { service, request, mission } = await setup();
    const ai = (await service.ingestEvent({ event_key: "ai1", source: "cf", kind: "reply", project_code: "Cf", origin: "ai", summary: "AI 返信" })).event;
    expect(await codeOf(() => request("r1", [ai.seq]))).toBe("evidence_ai_only");
    expect(await service.repo.recentDecisions(mission.id, 10)).toHaveLength(0);
  });

  it("holds gated kinds for a human and never releases them automatically", async () => {
    const { request, human, service } = await setup();
    const row = (await request("r1", [(await human("c1")).seq], { kind: "spec_change" })).request;
    expect(row.state).toBe("waiting_human");
    expect(await codeOf(() => service.humanAction(row.id, "accept", { actor: "neco" }))).toBe("invalid_state");
    expect((await service.humanAction(row.id, "approve", { actor: "neco" })).state).toBe("queued");
  });

  it("stops accepting after the mission is stopped but keeps existing requests", async () => {
    const { request, human, service, mission } = await setup();
    const row = (await request("r1", [(await human("c1")).seq])).request;
    await service.setMissionStatus(mission.id, "stopped");
    expect(await codeOf(async () => request("r2", [(await human("c2", "variant/2")).seq]))).toBe("mission_stopped");
    expect((await service.repo.findRequest(row.id))?.state).toBe("queued");
  });

  it("enforces the concurrent limit", async () => {
    const { request, human } = await setup();
    await request("r1", [(await human("c1", "t1")).seq], { target_key: "t1" });
    await request("r2", [(await human("c2", "t2")).seq], { target_key: "t2" });
    expect(await codeOf(async () => request("r3", [(await human("c3", "t3")).seq], { target_key: "t3" }))).toBe("limit_open_requests");
  });
});

describe("decisions and acknowledgement (CC-MGMT-INV-04)", () => {
  it("only advances over events covered by a decision or request", async () => {
    const { service, token, human, request } = await setup();
    const mission = await service.authenticate(token);
    const a = (await human("c1")).seq;
    const b = (await human("c2")).seq;
    expect(await codeOf(() => service.acknowledge(mission, { seq: b }))).toBe("undecided_changes");
    await service.recordDecision(mission, { decision_key: "d1", verdict: "wait", evidence_seqs: [a], rationale: "様子見" });
    expect((await service.acknowledge(mission, { seq: a })).acknowledged_seq).toBe(a);
    await request("r1", [b]);
    expect((await service.acknowledge(mission, { seq: b })).acknowledged_seq).toBe(b);
    expect((await service.acknowledge(mission, { seq: a })).acknowledged_seq).toBe(b);
  });

  it("does not require decisions for Cc's own lifecycle events", async () => {
    const { service, token, human, request } = await setup();
    const mission = await service.authenticate(token);
    const seq = (await human("c1")).seq;
    await request("r1", [seq]);
    const changes = await service.changes(mission, null, 100);
    expect(changes.events.some((e) => e.source === "cc" && e.origin === "system")).toBe(true);
    expect((await service.acknowledge(mission, { seq: changes.next_after })).acknowledged_seq).toBe(changes.next_after);
  });
});

describe("human card deliveries (CC-MGMT-06)", () => {
  it("returns cards only for states that need a human and records the delivered revision", async () => {
    const { service, request, human } = await setup();
    const queued = (await request("r1", [(await human("c1")).seq])).request;
    const gated = (await request("r2", [(await human("c2", "variant/2")).seq], { kind: "spec_change", target_key: "variant/2" })).request;
    const first = await service.deliveries();
    expect(first.map((d) => d.request.id)).toEqual([gated.id]);
    expect(first[0]?.actions).toEqual(["approve", "reject"]);
    expect((await service.repo.findRequest(queued.id))?.delivered_revision).toBe(queued.revision);
    await service.recordDelivery(gated.id, { revision: gated.revision, message_id: "123" });
    expect(await service.deliveries()).toEqual([]);
    await service.humanAction(gated.id, "approve", { actor: "discord:1" });
    const edited = await service.deliveries();
    expect(edited.map((d) => [d.request.id, d.request.discord_message_id, d.actions])).toEqual([[gated.id, "123", []]]);
  });

  it("never moves the delivered revision backwards", async () => {
    const { service, request, human } = await setup();
    const row = (await request("r1", [(await human("c1")).seq], { kind: "spec_change" })).request;
    await service.recordDelivery(row.id, { revision: 3, message_id: "9" });
    expect((await service.recordDelivery(row.id, { revision: 1 })).delivered_revision).toBe(3);
  });
});

describe("outcome and acceptance (CC-MGMT-05)", () => {
  it("lets only the assignee record an outcome and only a human accept it", async () => {
    const { request, human, repo, service } = await setup();
    const row = (await request("r1", [(await human("c1")).seq])).request;
    const dispatched = (await repo.transition(row, { state: "dispatched", session_id: "sess-1" }, 1))!;
    expect(await codeOf(() => service.recordOutcome(dispatched.id, { session_id: "other", summary: "x" }))).toBe("not_assignee");
    const recorded = await service.recordOutcome(dispatched.id, { session_id: "sess-1", summary: "議論した", refs: ["di:42"] });
    expect(recorded).toMatchObject({ state: "outcome_recorded", outcome_refs: ["di:42"] });
    expect((await service.humanAction(recorded.id, "accept", { actor: "neco" })).state).toBe("accepted");
    expect((await service.humanAction(recorded.id, "effect_confirmed", { actor: "neco", note: "試遊で解消" })).state).toBe("effect_confirmed");
  });
});

describe("Cc 自身の記録と記録の購読 (spec/feature/gen5-flow-driver.md)", () => {
  it("recordInternalEvent は source cc で 1 度だけ積み、 保存の後に購読側へ渡す。 外部の ingest も渡す", async () => {
    const { service, repo } = await setup();
    const seen: string[] = [];
    const stop = service.onEventRecorded((event) => seen.push(`${event.source}:${event.kind}`));
    const input = { event_key: "cc:gen5-stage:abc", kind: "gen5-stage", project_code: "Cf", target_key: null, origin: "system" as const, summary: "なし→1" };
    expect(await service.recordInternalEvent(input)).toBe(true);
    expect(await service.recordInternalEvent(input)).toBe(false);
    expect(await repo.findEventByKey("cc:gen5-stage:abc")).toMatchObject({ source: "cc", origin: "system" });
    await service.ingestEvent({ event_key: "di-1", source: "di", kind: "improvement_proposal", project_code: "Cf", origin: "ai", summary: "s" });
    await service.ingestEvent({ event_key: "di-1", source: "di", kind: "improvement_proposal", project_code: "Cf", origin: "ai", summary: "s" });
    stop();
    await service.ingestEvent({ event_key: "di-2", source: "di", kind: "improvement_proposal", project_code: "Cf", origin: "ai", summary: "s" });
    expect(seen).toEqual(["cc:gen5-stage", "di:improvement_proposal"]);
    expect(await repo.latestEventOfKind("Cf", "cc", "gen5-stage")).toMatchObject({ summary: "なし→1" });
  });

  it("購読側が投げても受付は失敗しない", async () => {
    const { service } = await setup();
    service.onEventRecorded(() => { throw new Error("listener"); });
    await expect(service.ingestEvent({ event_key: "x-1", source: "ig", kind: "playtest-review", project_code: "Cf", origin: "ai", summary: "s" }))
      .resolves.toMatchObject({ created: true });
  });
});
