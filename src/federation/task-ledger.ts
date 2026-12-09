/**
 * 管制のタスク台帳 (SPEC-FED-TASK-ASSIGN の配線)。 判断は task-assignment-policy.ts の純関数に任せ、
 * ここは行の置き場と、 ランナーとのやり取り (フレームの組み立て) だけを持つ。
 *
 * - 管制は LLM を動かさない (CC-TASK-INV-01)。 台帳は表引き・状態遷移・フレームの送出だけ。
 * - 置き場はプロセス内のメモリ。 管制が落ちたら台帳は消え、 依頼はやり直しになる (DB への永続化は後続)。
 * - ランナーの種類 (`org-dedicated`) はランナーの申告を信じない。 管制側で専用ランナーと登録した拠点だけを
 *   専用として扱い、 それ以外の申告は `personal` に読み替える (CC-TASK-INV-06)。
 * - 断った (`declined`) ランナーには同じタスクを渡し直さない (同じ設定で断り続けるのを避ける)。
 *
 * @implements spec/feature/federation-task-assignment.md
 */

import {
  decideResult,
  expireLease,
  grantLease,
  newAssignmentRecord,
  renewLease,
  runnerIneligibility,
  selectRunner,
  TASK_LEASE_MS,
  type AssignableTask,
  type AssignmentRecord,
  type AssignmentState,
  type ResultInput,
  type RunnerCapability,
  type TaskDataClass,
  type TaskStage,
} from "./task-assignment-policy.js";
import type {
  FederationFrameInput,
  FederationTaskClaimFrame,
  FederationTaskHeartbeatFrame,
  FederationTaskResultFrame,
  FederationTaskVerdictFrame,
} from "./protocol.js";

/** ランナーから管制へ届くタスクのフレーム。 */
export type FederationTaskSiteFrame =
  | FederationTaskClaimFrame
  | FederationTaskHeartbeatFrame
  | FederationTaskVerdictFrame
  | FederationTaskResultFrame;

export const TASK_SITE_FRAME_TYPES = ["task-claim", "task-heartbeat", "task-verdict", "task-result"] as const;

export function isTaskSiteFrameType(type: string): type is FederationTaskSiteFrame["type"] {
  return (TASK_SITE_FRAME_TYPES as readonly string[]).includes(type);
}

export interface SubmitTaskInput {
  project: string;
  provider: string;
  dataClass: TaskDataClass;
  untrustedInput: boolean;
  brief: string;
  /** 既定は精査から (`review`)。 精査を通ったら台帳が作業の段へ切り替える。 */
  stage?: TaskStage;
}

/** API で見せる行。 本文 (brief) は出さない (台帳の外へ写しを増やさない)。 */
export interface TaskView {
  taskId: string;
  state: AssignmentState;
  stage: TaskStage;
  project: string;
  provider: string;
  dataClass: TaskDataClass;
  untrustedInput: boolean;
  runnerId: string | null;
  leaseExpiresAt: number | null;
  attempts: number;
  createdAt: number;
  /** 最後に受け付けた精査の結果 / 作業の結果。 */
  verdict: { verdict: string; reason: string } | null;
  result: { outcome: string; summary: string; resultUrl: string | null; usage: { inputTokens: number; outputTokens: number } | null } | null;
  /** 着手前に断ったランナー。 */
  declinedBy: readonly string[];
}

export interface RunnerView {
  runnerId: string;
  kind: RunnerCapability["kind"];
  /** ランナーが申告した種類 (管制が読み替える前)。 */
  declaredKind: RunnerCapability["kind"];
  connected: boolean;
  active: number;
  capacity: number;
  providers: readonly string[];
  projects: readonly string[];
  contracts: RunnerCapability["contracts"];
  dataClassMax: TaskDataClass;
}

export interface TaskLedgerDeps {
  /** ランナーへフレームを送る。 繋がっていなければ false。 */
  send: (runnerId: string, frame: FederationFrameInput) => boolean;
  /** 専用ランナーとして登録した拠点か (未注入なら専用ランナーは無い)。 */
  isDedicatedRunner?: (runnerId: string) => boolean;
  now?: () => number;
  newId?: (prefix: "task" | "asg" | "req") => string;
  leaseMs?: number;
}

export interface TaskLedger {
  submit(input: SubmitTaskInput): TaskView;
  get(taskId: string): TaskView | null;
  list(): TaskView[];
  runners(): RunnerView[];
  /** ランナーから届いたフレームを処理する (応答はその場で send する)。 */
  handleFrame(runnerId: string, frame: FederationTaskSiteFrame): void;
  /** ランナーの接続が切れた。 貸出は期限まで残す (再接続して延長できる)。 */
  detach(runnerId: string): void;
  /** 期限切れの貸出を待ち行列へ戻し、 配れるものを配る。 */
  tick(): void;
}

interface TaskRow {
  record: AssignmentRecord;
  stage: TaskStage;
  project: string;
  provider: string;
  dataClass: TaskDataClass;
  untrustedInput: boolean;
  brief: string;
  createdAt: number;
  verdict: TaskView["verdict"];
  result: TaskView["result"];
  declinedBy: Set<string>;
}

interface RunnerRow {
  runnerId: string;
  declaredKind: RunnerCapability["kind"];
  connected: boolean;
  /** 最後の claim で申告した空き。 */
  free: number;
  providers: readonly string[];
  projects: readonly string[];
  contracts: RunnerCapability["contracts"];
  dataClassMax: TaskDataClass;
  /** 最後の claim の request_id (配る task-assign はこれに応える)。 */
  lastClaimId: string;
}

let fallbackCounter = 0;

function defaultNewId(prefix: string): string {
  fallbackCounter += 1;
  return `${prefix}-${Date.now().toString(36)}-${fallbackCounter.toString(36)}-${Math.random().toString(36).slice(2, 8)}`;
}

export function createTaskLedger(deps: TaskLedgerDeps): TaskLedger {
  const now = deps.now ?? (() => Date.now());
  const newId = deps.newId ?? defaultNewId;
  const leaseMs = deps.leaseMs ?? TASK_LEASE_MS;
  const isDedicated = deps.isDedicatedRunner ?? (() => false);
  const tasks = new Map<string, TaskRow>();
  const runnerRows = new Map<string, RunnerRow>();

  function activeOf(runnerId: string): number {
    let count = 0;
    for (const row of tasks.values()) {
      if (row.record.state === "leased" && row.record.runnerId === runnerId) count += 1;
    }
    return count;
  }

  function capabilityOf(runner: RunnerRow): RunnerCapability {
    const active = activeOf(runner.runnerId);
    return {
      runnerId: runner.runnerId,
      // 専用ランナーの申告は、 管制が専用と登録した拠点のときだけ認める。
      kind: runner.declaredKind === "org-dedicated" && isDedicated(runner.runnerId) ? "org-dedicated" : "personal",
      connected: runner.connected,
      active,
      capacity: active + runner.free,
      providers: runner.providers,
      projects: runner.projects,
      contracts: runner.contracts,
      dataClassMax: runner.dataClassMax,
    };
  }

  function assignableOf(row: TaskRow): AssignableTask {
    return {
      taskId: row.record.taskId,
      stage: row.stage,
      contract: "org-key",
      project: row.project,
      provider: row.provider,
      dataClass: row.dataClass,
      untrustedInput: row.untrustedInput,
    };
  }

  function view(row: TaskRow): TaskView {
    return {
      taskId: row.record.taskId,
      state: row.record.state,
      stage: row.stage,
      project: row.project,
      provider: row.provider,
      dataClass: row.dataClass,
      untrustedInput: row.untrustedInput,
      runnerId: row.record.state === "leased" ? row.record.runnerId : null,
      leaseExpiresAt: row.record.leaseExpiresAt,
      attempts: row.record.attempts,
      createdAt: row.createdAt,
      verdict: row.verdict,
      result: row.result,
      declinedBy: [...row.declinedBy].sort(),
    };
  }

  /** 待ち行列のタスクを古い順に、 引き受けられるランナーへ貸し出す。 ランナーごとに 1 通の task-assign にまとめる。 */
  function dispatch(): void {
    const batches = new Map<string, Array<{ row: TaskRow; assignmentId: string }>>();
    const queued = [...tasks.values()]
      .filter((row) => row.record.state === "queued")
      .sort((a, b) => a.createdAt - b.createdAt || (a.record.taskId < b.record.taskId ? -1 : 1));
    for (const row of queued) {
      const candidates = [...runnerRows.values()]
        .filter((runner) => !row.declinedBy.has(runner.runnerId))
        .map(capabilityOf);
      const chosen = selectRunner(assignableOf(row), candidates);
      if (!chosen) continue;
      const assignmentId = newId("asg");
      const next = grantLease(row.record, { assignmentId, runnerId: chosen.runnerId, now: now(), leaseMs });
      if (!next) continue;
      row.record = next;
      const runner = runnerRows.get(chosen.runnerId);
      if (runner) runner.free = Math.max(0, runner.free - 1);
      const batch = batches.get(chosen.runnerId) ?? [];
      batch.push({ row, assignmentId });
      batches.set(chosen.runnerId, batch);
    }
    for (const [runnerId, batch] of batches) {
      const runner = runnerRows.get(runnerId);
      const sent = deps.send(runnerId, {
        type: "task-assign",
        request_id: runner?.lastClaimId ?? newId("req"),
        assignments: batch.map(({ row, assignmentId }) => ({
          assignment_id: assignmentId,
          task_id: row.record.taskId,
          lease_expires_at: row.record.leaseExpiresAt ?? now(),
          contract: "org-key" as const,
          stage: row.stage,
          project: row.project,
          provider: row.provider,
          data_class: row.dataClass,
          untrusted_input: row.untrustedInput,
          brief: row.brief,
        })),
      });
      // 送れなかった貸出は期限切れを待たずに戻す (回数は数えたまま。 繋がらないランナーを回し続けない)。
      if (!sent) {
        if (runner) runner.connected = false;
        for (const { row } of batch) row.record = expireLease(row.record, Number.POSITIVE_INFINITY);
      }
    }
  }

  function findByAssignment(assignmentId: string): TaskRow | null {
    for (const row of tasks.values()) {
      if (row.record.assignmentId === assignmentId || row.record.settled?.assignmentId === assignmentId) return row;
    }
    return null;
  }

  function settle(runnerId: string, assignmentId: string, result: ResultInput, apply: (row: TaskRow) => void): void {
    const row = findByAssignment(assignmentId);
    if (!row) {
      deps.send(runnerId, { type: "task-result-ack", assignment_id: assignmentId, accepted: false, reason: "unknown-assignment" });
      return;
    }
    const decision = decideResult(row.record, { assignmentId, runnerId, now: now(), result });
    if (!decision.accepted) {
      deps.send(runnerId, { type: "task-result-ack", assignment_id: assignmentId, accepted: false, reason: decision.reason });
      return;
    }
    if (decision.duplicate) {
      deps.send(runnerId, { type: "task-result-ack", assignment_id: assignmentId, accepted: true, reason: "duplicate" });
      return;
    }
    row.record = decision.next;
    apply(row);
    deps.send(runnerId, { type: "task-result-ack", assignment_id: assignmentId, accepted: true });
    dispatch();
  }

  function onClaim(runnerId: string, frame: FederationTaskClaimFrame): void {
    const caps = frame.capabilities;
    runnerRows.set(runnerId, {
      runnerId,
      declaredKind: caps.runner_kind,
      connected: true,
      free: frame.capacity,
      providers: [...caps.providers],
      projects: [...caps.projects],
      contracts: [...caps.contracts],
      dataClassMax: caps.data_class_max,
      lastClaimId: frame.request_id,
    });
    const before = [...tasks.values()].filter((row) => row.record.state === "leased" && row.record.runnerId === runnerId).length;
    dispatch();
    const after = [...tasks.values()].filter((row) => row.record.state === "leased" && row.record.runnerId === runnerId).length;
    // 配るものが無くても claim には空の task-assign で応える (ランナーが待ち状態を知るため)。
    if (after === before) deps.send(runnerId, { type: "task-assign", request_id: frame.request_id, assignments: [] });
  }

  function onHeartbeat(runnerId: string, frame: FederationTaskHeartbeatFrame): void {
    const leases = frame.assignment_ids.map((assignmentId) => {
      const row = findByAssignment(assignmentId);
      const renewed = row ? renewLease(row.record, { assignmentId, runnerId, now: now(), leaseMs }) : null;
      if (row && renewed) row.record = renewed;
      return { assignment_id: assignmentId, lease_expires_at: renewed?.leaseExpiresAt ?? null };
    });
    const runner = runnerRows.get(runnerId);
    if (runner) runner.connected = true;
    deps.send(runnerId, { type: "task-lease", leases });
  }

  function onVerdict(runnerId: string, frame: FederationTaskVerdictFrame): void {
    settle(runnerId, frame.assignment_id, { kind: "verdict", verdict: frame.verdict }, (row) => {
      row.verdict = { verdict: frame.verdict, reason: frame.reason };
      // 精査を通ったら作業の段として配り直す。
      if (frame.verdict === "proceed") row.stage = "work";
    });
  }

  function onResult(runnerId: string, frame: FederationTaskResultFrame): void {
    settle(runnerId, frame.assignment_id, { kind: "outcome", outcome: frame.outcome }, (row) => {
      if (frame.outcome === "declined") row.declinedBy.add(runnerId);
      row.result = {
        outcome: frame.outcome,
        summary: frame.summary,
        resultUrl: frame.result_url ?? null,
        usage: frame.usage ? { inputTokens: frame.usage.input_tokens, outputTokens: frame.usage.output_tokens } : null,
      };
    });
  }

  return {
    submit(input) {
      const taskId = newId("task");
      const row: TaskRow = {
        record: newAssignmentRecord(taskId),
        stage: input.stage ?? "review",
        project: input.project,
        provider: input.provider,
        dataClass: input.dataClass,
        untrustedInput: input.untrustedInput,
        brief: input.brief,
        createdAt: now(),
        verdict: null,
        result: null,
        declinedBy: new Set(),
      };
      tasks.set(taskId, row);
      dispatch();
      return view(row);
    },
    get(taskId) {
      const row = tasks.get(taskId);
      return row ? view(row) : null;
    },
    list() {
      return [...tasks.values()].sort((a, b) => a.createdAt - b.createdAt).map(view);
    },
    runners() {
      return [...runnerRows.values()]
        .sort((a, b) => (a.runnerId < b.runnerId ? -1 : 1))
        .map((runner) => {
          const capability = capabilityOf(runner);
          return {
            runnerId: runner.runnerId,
            kind: capability.kind,
            declaredKind: runner.declaredKind,
            connected: runner.connected,
            active: capability.active,
            capacity: capability.capacity,
            providers: runner.providers,
            projects: runner.projects,
            contracts: runner.contracts,
            dataClassMax: runner.dataClassMax,
          };
        });
    },
    handleFrame(runnerId, frame) {
      switch (frame.type) {
        case "task-claim": return onClaim(runnerId, frame);
        case "task-heartbeat": return onHeartbeat(runnerId, frame);
        case "task-verdict": return onVerdict(runnerId, frame);
        case "task-result": return onResult(runnerId, frame);
      }
    },
    detach(runnerId) {
      const runner = runnerRows.get(runnerId);
      if (runner) runner.connected = false;
    },
    tick() {
      const at = now();
      for (const row of tasks.values()) row.record = expireLease(row.record, at);
      dispatch();
    },
  };
}

/** なぜ配られていないかを API で見せるための理由 (配布の判断と同じ純関数を使う)。 */
export function pendingReasons(ledger: Pick<TaskLedger, "runners">, task: TaskView): Array<{ runnerId: string; reason: string }> {
  const assignable: AssignableTask = {
    taskId: task.taskId,
    stage: task.stage,
    contract: "org-key",
    project: task.project,
    provider: task.provider,
    dataClass: task.dataClass,
    untrustedInput: task.untrustedInput,
  };
  return ledger.runners().map((runner) => {
    if (task.declinedBy.includes(runner.runnerId)) return { runnerId: runner.runnerId, reason: "declined" };
    const reason = runnerIneligibility(assignable, {
      runnerId: runner.runnerId,
      kind: runner.kind,
      connected: runner.connected,
      active: runner.active,
      capacity: runner.capacity,
      providers: runner.providers,
      projects: runner.projects,
      contracts: runner.contracts,
      dataClassMax: runner.dataClassMax,
    });
    return { runnerId: runner.runnerId, reason: reason ?? "eligible" };
  });
}
