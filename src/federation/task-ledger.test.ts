import { describe, expect, it } from "vitest";
import { createTaskLedger, pendingReasons, type TaskLedgerDeps } from "./task-ledger.js";
import type { FederationFrameInput, FederationTaskClaimFrame } from "./protocol.js";
import { TASK_LEASE_MS, TASK_MAX_ATTEMPTS } from "./task-assignment-policy.js";

type Sent = { runnerId: string; frame: FederationFrameInput };

function setup(overrides: Partial<TaskLedgerDeps> = {}) {
  const sent: Sent[] = [];
  let clock = 1_000_000;
  let counter = 0;
  const ledger = createTaskLedger({
    send: (runnerId, frame) => { sent.push({ runnerId, frame }); return true; },
    now: () => clock,
    newId: (prefix) => `${prefix}-${++counter}`,
    ...overrides,
  });
  return {
    ledger,
    sent,
    advance: (ms: number) => { clock += ms; },
    take: () => sent.splice(0, sent.length),
  };
}

function claim(overrides: Partial<FederationTaskClaimFrame["capabilities"]> = {}, capacity = 1, requestId = "c-1"): FederationTaskClaimFrame {
  return {
    v: 1,
    type: "task-claim",
    request_id: requestId,
    capacity,
    capabilities: {
      runner_kind: "personal",
      providers: ["claude"],
      projects: ["concordia"],
      contracts: ["org-key"],
      data_class_max: "internal",
      ...overrides,
    },
  };
}

const TASK = { project: "concordia", provider: "claude", dataClass: "internal" as const, untrustedInput: false, brief: "README を確認する" };

function assignments(sent: Sent[]) {
  return sent.flatMap(({ runnerId, frame }) => frame.type === "task-assign" ? frame.assignments.map((a) => ({ runnerId, ...a })) : []);
}

describe("task ledger (SPEC-FED-TASK-ASSIGN)", () => {
  it("claim で待ち行列のタスクを精査の段として貸し出す (CC-TASK-S1)", () => {
    const { ledger, take } = setup();
    const task = ledger.submit(TASK);
    expect(task.state).toBe("queued");
    ledger.handleFrame("runner-a", claim());
    const assigned = assignments(take());
    expect(assigned).toHaveLength(1);
    expect(assigned[0]).toMatchObject({ runnerId: "runner-a", task_id: task.taskId, stage: "review", contract: "org-key", brief: TASK.brief });
    expect(ledger.get(task.taskId)?.state).toBe("leased");
  });

  it("配るものが無い claim には空の task-assign で応える", () => {
    const { ledger, take } = setup();
    ledger.handleFrame("runner-a", claim());
    expect(take()).toEqual([{ runnerId: "runner-a", frame: { type: "task-assign", request_id: "c-1", assignments: [] } }]);
  });

  it("後から登録したタスクは接続中のランナーへすぐ配る", () => {
    const { ledger, take } = setup();
    ledger.handleFrame("runner-a", claim());
    take();
    ledger.submit(TASK);
    expect(assignments(take())).toHaveLength(1);
  });

  it("精査が proceed なら作業の段として配り直し、 作業の結果で完了する (CC-TASK-S2 / S4)", () => {
    const { ledger, take } = setup();
    const task = ledger.submit(TASK);
    ledger.handleFrame("runner-a", claim({}, 2));
    const [review] = assignments(take());
    ledger.handleFrame("runner-a", { v: 1, type: "task-verdict", assignment_id: review!.assignment_id, verdict: "proceed", reason: "未着手" });
    const afterVerdict = take();
    expect(afterVerdict.find((s) => s.frame.type === "task-result-ack")?.frame).toMatchObject({ accepted: true });
    const [work] = assignments(afterVerdict);
    expect(work).toMatchObject({ stage: "work", task_id: task.taskId });
    expect(work!.assignment_id).not.toBe(review!.assignment_id);
    ledger.handleFrame("runner-a", { v: 1, type: "task-result", assignment_id: work!.assignment_id, outcome: "done", summary: "確認した" });
    expect(take()).toEqual([{ runnerId: "runner-a", frame: { type: "task-result-ack", assignment_id: work!.assignment_id, accepted: true } }]);
    expect(ledger.get(task.taskId)).toMatchObject({ state: "done", stage: "work", result: { outcome: "done", summary: "確認した" }, verdict: { verdict: "proceed" } });
  });

  it("結果の再送は重複として受け付け、 台帳を変えない (CC-TASK-INV-04)", () => {
    const { ledger, take } = setup();
    const task = ledger.submit({ ...TASK, stage: "work" });
    ledger.handleFrame("runner-a", claim());
    const [work] = assignments(take());
    const result = { v: 1 as const, type: "task-result" as const, assignment_id: work!.assignment_id, outcome: "done" as const, summary: "1 回目" };
    ledger.handleFrame("runner-a", result);
    take();
    ledger.handleFrame("runner-a", { ...result, summary: "2 回目" });
    expect(take()[0]!.frame).toMatchObject({ type: "task-result-ack", accepted: true, reason: "duplicate" });
    expect(ledger.get(task.taskId)?.result?.summary).toBe("1 回目");
  });

  it("持ち主でないランナーの結果は受け付けない (CC-TASK-INV-03)", () => {
    const { ledger, take } = setup();
    ledger.submit({ ...TASK, stage: "work" });
    ledger.handleFrame("runner-a", claim());
    const [work] = assignments(take());
    ledger.handleFrame("runner-b", { v: 1, type: "task-result", assignment_id: work!.assignment_id, outcome: "done", summary: "x" });
    expect(take()[0]).toEqual({ runnerId: "runner-b", frame: { type: "task-result-ack", assignment_id: work!.assignment_id, accepted: false, reason: "not-holder" } });
  });

  it("延長は持ち主・期限内だけ。 期限切れは待ち行列へ戻り、 古い貸出の延長は null (CC-TASK-S3 / INV-05)", () => {
    const { ledger, take, advance } = setup();
    const task = ledger.submit({ ...TASK, stage: "work" });
    ledger.handleFrame("runner-a", claim());
    const [work] = assignments(take());
    advance(TASK_LEASE_MS - 1);
    ledger.handleFrame("runner-a", { v: 1, type: "task-heartbeat", assignment_ids: [work!.assignment_id] });
    const lease = take()[0]!.frame;
    expect(lease).toMatchObject({ type: "task-lease", leases: [{ assignment_id: work!.assignment_id, lease_expires_at: expect.any(Number) }] });
    advance(TASK_LEASE_MS);
    ledger.detach("runner-a");
    ledger.tick();
    expect(ledger.get(task.taskId)?.state).toBe("queued");
    ledger.handleFrame("runner-a", { v: 1, type: "task-heartbeat", assignment_ids: [work!.assignment_id] });
    const after = take();
    expect(after.find((s) => s.frame.type === "task-lease")?.frame).toEqual({ type: "task-lease", leases: [{ assignment_id: work!.assignment_id, lease_expires_at: null }] });
  });

  it("断ったランナーには渡し直さず、 別のランナーへ回す", () => {
    const { ledger, take } = setup();
    const task = ledger.submit({ ...TASK, stage: "work" });
    ledger.handleFrame("runner-a", claim());
    const [first] = assignments(take());
    ledger.handleFrame("runner-b", claim({}, 1, "c-b"));
    take();
    ledger.handleFrame("runner-a", { v: 1, type: "task-result", assignment_id: first!.assignment_id, outcome: "declined", summary: "キー未保持" });
    const [second] = assignments(take());
    expect(second).toMatchObject({ runnerId: "runner-b", task_id: task.taskId });
    expect(ledger.get(task.taskId)?.declinedBy).toEqual(["runner-a"]);
  });

  it("配った回数が上限に達したら失敗にする", () => {
    const { ledger, take, advance } = setup();
    const task = ledger.submit({ ...TASK, stage: "work" });
    for (let i = 0; i < TASK_MAX_ATTEMPTS; i += 1) {
      ledger.handleFrame("runner-a", claim({}, 1, `c-${i}`));
      take();
      advance(TASK_LEASE_MS + 1);
      ledger.tick();
    }
    expect(ledger.get(task.taskId)?.state).toBe("failed");
  });

  it("未信頼の入力は管制が専用と登録したランナーだけに渡す (CC-TASK-INV-06)", () => {
    const { ledger, take } = setup({ isDedicatedRunner: (id) => id === "org-runner" });
    const task = ledger.submit({ ...TASK, untrustedInput: true });
    // 専用と申告しても、 登録が無ければ personal として扱う。
    ledger.handleFrame("self-declared", claim({ runner_kind: "org-dedicated" }, 1, "c-s"));
    expect(assignments(take())).toHaveLength(0);
    expect(ledger.runners().find((r) => r.runnerId === "self-declared")).toMatchObject({ kind: "personal", declaredKind: "org-dedicated" });
    expect(pendingReasons(ledger, ledger.get(task.taskId)!)).toEqual([{ runnerId: "self-declared", reason: "untrusted-needs-dedicated" }]);
    ledger.handleFrame("org-runner", claim({ runner_kind: "org-dedicated" }, 1, "c-o"));
    expect(assignments(take())).toMatchObject([{ runnerId: "org-runner", task_id: task.taskId }]);
  });

  it("データ区分がランナーの上限を超えるタスクは渡さない (CC-TASK-INV-07)", () => {
    const { ledger, take } = setup();
    ledger.submit({ ...TASK, dataClass: "confidential" });
    ledger.handleFrame("runner-a", claim({ data_class_max: "internal" }));
    expect(assignments(take())).toHaveLength(0);
  });

  it("組織キーを申告しないランナーには渡さない (CC-TASK-INV-02)", () => {
    const { ledger, take } = setup();
    ledger.submit(TASK);
    ledger.handleFrame("runner-a", claim({ contracts: [] }));
    expect(assignments(take())).toHaveLength(0);
  });

  it("送れなかった貸出はすぐ待ち行列へ戻し、 ランナーを未接続にする", () => {
    const { ledger } = setup({ send: () => false });
    const task = ledger.submit(TASK);
    ledger.handleFrame("runner-a", claim());
    expect(ledger.get(task.taskId)?.state).toBe("queued");
    expect(ledger.runners()[0]?.connected).toBe(false);
  });
});
