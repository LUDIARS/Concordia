/**
 * 管制がランナーへタスクを配る判断 (SPEC-FED-TASK-ASSIGN)。 純関数だけを置く。
 *
 * - 管制は LLM を動かさない。 ここでの判断は表引き・数値比較・状態遷移だけ (CC-TASK-INV-01)。
 * - 配るタスクは組織キーで動かすものだけ。 個人契約で動くタスクは配らない (CC-TASK-INV-02)。
 * - 1 つのタスクに有効な貸出は 1 つだけ。 結果を受け付けるのは貸出の持ち主だけ (CC-TASK-INV-03)。
 * - 未信頼の入力 (組織外の依頼者が書いた本文) は、 組織が置く専用ランナーにだけ渡す (CC-TASK-INV-06)。
 *
 * ランナー側の確かめ直し (組織キー以外を断る等) はランナーの実装が持つ。 ランナーは別リポジトリで作り直すため、
 * ここには管制側の判断だけを置き、 ランナーが守る規則は spec/feature/federation-task-assignment.md に書く。
 *
 * @implements spec/feature/federation-task-assignment.md
 */

/** ランナーで動かすときの契約。 配るタスクは組織キーだけ (個人契約は持ち主がランナーの端末で直接操作したときだけ)。 */
export const TASK_CONTRACTS = ["org-key"] as const;
export type TaskContract = (typeof TASK_CONTRACTS)[number];

/** 着手前の精査か、作業か。 精査の結果は verdict で返り、管制が規則で次を決める。 */
export const TASK_STAGES = ["review", "work"] as const;
export type TaskStage = (typeof TASK_STAGES)[number];

/** データ区分 (spec/plan/2026-12-05-distributed-execution-design.md 第 6 章)。 後ろほど上位。 */
export const TASK_DATA_CLASSES = ["public", "internal", "confidential", "customer-data", "personal-data"] as const;
export type TaskDataClass = (typeof TASK_DATA_CLASSES)[number];

/** ランナーの種類。 `org-dedicated` は組織が置く専用のランナー、 `personal` は個人の PC のランナー。 */
export const RUNNER_KINDS = ["personal", "org-dedicated"] as const;
export type RunnerKind = (typeof RUNNER_KINDS)[number];

/** 精査の結果。 管制はこの値だけを見て次の手を規則で決める。 */
export const TASK_VERDICTS = ["proceed", "already-done", "needs-human", "reject"] as const;
export type TaskVerdict = (typeof TASK_VERDICTS)[number];

/** 作業の結果。 `declined` は着手前にランナーが断ったもの (別のランナーへ回せる)。 */
export const TASK_OUTCOMES = ["done", "failed", "declined"] as const;
export type TaskOutcome = (typeof TASK_OUTCOMES)[number];

export function dataClassRank(value: TaskDataClass): number {
  return TASK_DATA_CLASSES.indexOf(value);
}

/** 配るタスク (管制の台帳の行の写し)。 */
export interface AssignableTask {
  taskId: string;
  stage: TaskStage;
  contract: TaskContract;
  project: string;
  provider: string;
  dataClass: TaskDataClass;
  /** 組織外の依頼者が書いた本文を含むか。 */
  untrustedInput: boolean;
}

/** 管制から見たランナーの能力 (ランナーが claim で申告し、管制が接続の認証で持ち主を確かめたもの)。 */
export interface RunnerCapability {
  runnerId: string;
  kind: RunnerKind;
  connected: boolean;
  /** いま引き受けている件数と、引き受けられる上限。 */
  active: number;
  capacity: number;
  providers: readonly string[];
  projects: readonly string[];
  /** この管制の組織キーを持っているか (ランナーが申告する。 キーそのものは送らない)。 */
  contracts: readonly TaskContract[];
  dataClassMax: TaskDataClass;
}

export type RunnerIneligibleReason =
  | "disconnected"
  | "full"
  | "provider"
  | "project"
  | "contract"
  | "data-class"
  | "untrusted-needs-dedicated";

/** ランナーがこのタスクを引き受けられるか。 引き受けられなければ最初に当たった理由を返す。 */
export function runnerIneligibility(task: AssignableTask, runner: RunnerCapability): RunnerIneligibleReason | null {
  if (!runner.connected) return "disconnected";
  if (runner.active >= runner.capacity) return "full";
  if (!runner.contracts.includes(task.contract)) return "contract";
  if (!runner.providers.includes(task.provider)) return "provider";
  if (!runner.projects.includes(task.project)) return "project";
  if (dataClassRank(task.dataClass) > dataClassRank(runner.dataClassMax)) return "data-class";
  if (task.untrustedInput && runner.kind !== "org-dedicated") return "untrusted-needs-dedicated";
  return null;
}

/**
 * 引き受けられるランナーから 1 つ選ぶ。 引き受け中の件数が少ない順、 同じなら runnerId の昇順。
 * 同じ入力からは必ず同じランナーを選ぶ。 該当なしは null (タスクは待ち行列に残る)。
 */
export function selectRunner(task: AssignableTask, runners: readonly RunnerCapability[]): RunnerCapability | null {
  const eligible = runners.filter((runner) => runnerIneligibility(task, runner) === null);
  if (eligible.length === 0) return null;
  return [...eligible].sort((a, b) => a.active - b.active || compareIds(a.runnerId, b.runnerId))[0] ?? null;
}

function compareIds(a: string, b: string): number {
  return a < b ? -1 : a > b ? 1 : 0;
}

/** 貸出の既定の長さと、期限切れで配り直す上限。 */
export const TASK_LEASE_MS = 5 * 60_000;
export const TASK_MAX_ATTEMPTS = 3;

export type AssignmentState = "queued" | "leased" | "done" | "failed" | "needs-human" | "rejected";

/** 台帳の 1 行の判断に要る部分。 */
export interface AssignmentRecord {
  taskId: string;
  state: AssignmentState;
  /** 最後に貸し出した貸出の ID と持ち主。 貸し出すたびに新しくする (古い貸出の結果を見分けるため)。 */
  assignmentId: string | null;
  runnerId: string | null;
  /** 貸出中だけ値を持つ。 */
  leaseExpiresAt: number | null;
  attempts: number;
  /** 結果を受け付けた貸出。 同じ結果の再送を重複として扱うために残す。 */
  settled: { assignmentId: string; runnerId: string } | null;
}

export function newAssignmentRecord(taskId: string): AssignmentRecord {
  return { taskId, state: "queued", assignmentId: null, runnerId: null, leaseExpiresAt: null, attempts: 0, settled: null };
}

/** 貸し出す。 待ち行列にある行だけ。 */
export function grantLease(
  record: AssignmentRecord,
  input: { assignmentId: string; runnerId: string; now: number; leaseMs?: number },
): AssignmentRecord | null {
  if (record.state !== "queued") return null;
  return {
    ...record,
    state: "leased",
    assignmentId: input.assignmentId,
    runnerId: input.runnerId,
    leaseExpiresAt: input.now + (input.leaseMs ?? TASK_LEASE_MS),
    attempts: record.attempts + 1,
  };
}

function holdsLiveLease(record: AssignmentRecord, assignmentId: string, runnerId: string, now: number): boolean {
  return record.state === "leased"
    && record.assignmentId === assignmentId
    && record.runnerId === runnerId
    && record.leaseExpiresAt !== null
    && now < record.leaseExpiresAt;
}

/** 生存の通知で貸出を延ばす。 持ち主で、期限内のときだけ。 延ばせなければ null (ランナーは作業を止める)。 */
export function renewLease(
  record: AssignmentRecord,
  input: { assignmentId: string; runnerId: string; now: number; leaseMs?: number },
): AssignmentRecord | null {
  if (!holdsLiveLease(record, input.assignmentId, input.runnerId, input.now)) return null;
  return { ...record, leaseExpiresAt: input.now + (input.leaseMs ?? TASK_LEASE_MS) };
}

export type ResultInput =
  | { kind: "verdict"; verdict: TaskVerdict }
  | { kind: "outcome"; outcome: TaskOutcome };

export type ResultRejectReason = "not-holder" | "expired" | "unknown-assignment";

export type ResultDecision =
  | { accepted: true; duplicate: false; next: AssignmentRecord }
  | { accepted: true; duplicate: true }
  | { accepted: false; reason: ResultRejectReason };

/**
 * 結果 (精査の verdict か作業の outcome) を受け付けるか。
 * - 期限内の貸出の持ち主からだけ受け付ける。
 * - 受け付け済みの貸出の結果がもう一度届いたら (再送)、 重複として受け付け、 台帳は変えない。
 * - 期限切れの貸出や、 別の貸出の結果は受け付けない。
 */
export function decideResult(
  record: AssignmentRecord,
  input: { assignmentId: string; runnerId: string; now: number; result: ResultInput },
): ResultDecision {
  if (record.settled !== null && record.settled.assignmentId === input.assignmentId) {
    return record.settled.runnerId === input.runnerId
      ? { accepted: true, duplicate: true }
      : { accepted: false, reason: "not-holder" };
  }
  if (record.assignmentId !== input.assignmentId) return { accepted: false, reason: "unknown-assignment" };
  if (record.runnerId !== input.runnerId) return { accepted: false, reason: "not-holder" };
  if (!holdsLiveLease(record, input.assignmentId, input.runnerId, input.now)) return { accepted: false, reason: "expired" };
  return { accepted: true, duplicate: false, next: applyResult(record, input.result, input.assignmentId, input.runnerId) };
}

function applyResult(record: AssignmentRecord, result: ResultInput, assignmentId: string, runnerId: string): AssignmentRecord {
  const released: AssignmentRecord = { ...record, leaseExpiresAt: null, settled: { assignmentId, runnerId } };
  if (result.kind === "verdict") {
    switch (result.verdict) {
      // 精査を通った。 作業の段として配り直す (段の切り替えは台帳の持ち主が行う)。
      case "proceed": return { ...released, state: "queued", attempts: 0 };
      case "already-done": return { ...released, state: "done" };
      case "needs-human": return { ...released, state: "needs-human" };
      case "reject": return { ...released, state: "rejected" };
    }
  }
  switch (result.outcome) {
    case "done": return { ...released, state: "done" };
    case "failed": return { ...released, state: "failed" };
    // 断られた: 別のランナーへ回せるよう待ち行列へ戻す。 回数の上限は期限切れと同じに数える。
    case "declined": return requeueOrFail(released);
  }
}

function requeueOrFail(record: AssignmentRecord): AssignmentRecord {
  return { ...record, leaseExpiresAt: null, state: record.attempts >= TASK_MAX_ATTEMPTS ? "failed" : "queued" };
}

/** 期限切れの貸出を待ち行列へ戻す。 上限回数に達したものは失敗にする。 期限内の行は変えない。 */
export function expireLease(record: AssignmentRecord, now: number): AssignmentRecord {
  if (record.state !== "leased" || record.leaseExpiresAt === null || now < record.leaseExpiresAt) return record;
  return requeueOrFail(record);
}
