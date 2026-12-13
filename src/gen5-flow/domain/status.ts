/**
 * Gen5 の流れの状態の判定 (純関数、 spec/feature/gen5-flow-status.md CC-GEN5-STATUS-02/03/04)。
 * I/O・時計・環境変数を持ち込まない。 時刻は呼び手が渡す。
 */
import { resolvePlaytestProjectCode, type ProjectCodeCandidate } from "../../playtest-review/project-code.js";
import { parseGen5CycleSummary } from "./cycle.js";
import {
  CC_SOURCE, GEN5_CYCLE_KIND, MERGE_OBSERVED_SIGNAL, MERGE_QUEUED_SIGNAL, MERGE_RETURN_SOURCE, signalKey,
  type Gen5StepDefinition, type Gen5StepId,
} from "./steps.js";

export type Gen5StepState = "idle" | "active" | "stalled" | "no_signal" | "unknown";

/** ステップの証拠になった記録。 受付台帳から作るものは seq が null。 */
export interface Gen5Signal {
  seq: number | null;
  source: string;
  kind: string;
  summary: string;
  observed_at: number;
  received_at: number;
}

export interface Gen5StepView {
  id: Gen5StepId;
  name: string;
  owner: string;
  signals: string[];
  last_event: Gen5Signal | null;
  state: Gen5StepState;
  stalled_after_minutes: number;
}

export interface Gen5StepsJudgment {
  current_step: Gen5StepId | null;
  steps: Gen5StepView[];
}

const MINUTE_MS = 60_000;

/** a が b より新しいか。 observed_at → seq の順に比べる (seq が無い方は古いとみなす)。 */
function newer(a: Gen5Signal, b: Gen5Signal): boolean {
  if (a.observed_at !== b.observed_at) return a.observed_at > b.observed_at;
  return (a.seq ?? -1) > (b.seq ?? -1);
}

/** 各ステップの最後のシグナル。 同じシグナルが複数あれば最も新しいもの。 */
function lastSignalOf(step: Gen5StepDefinition, signals: readonly Gen5Signal[]): Gen5Signal | null {
  const wanted = new Set(step.signals);
  let last: Gen5Signal | null = null;
  for (const signal of signals) {
    if (!wanted.has(signalKey(signal.source, signal.kind))) continue;
    if (!last || newer(signal, last)) last = signal;
  }
  return last;
}

/** CC-GEN5-STATUS-02: 最後のシグナルから current_step と各ステップの state を決める。 */
export function judgeGen5Steps(
  steps: readonly Gen5StepDefinition[], signals: readonly Gen5Signal[], now: number,
): Gen5StepsJudgment {
  const lasts = steps.map((step) => ({ step, last: lastSignalOf(step, signals) }));
  let current: { id: Gen5StepId; last: Gen5Signal } | null = null;
  for (const { step, last } of lasts) {
    if (!last) continue;
    // 同じ新しさなら (同じ記録が 2 つのステップにあるときなど) 後のステップを current にする。
    if (!current || newer(last, current.last) || (!newer(current.last, last) && step.id > current.id)) {
      current = { id: step.id, last };
    }
  }
  const views = lasts.map(({ step, last }): Gen5StepView => {
    let state: Gen5StepState;
    if (!last) state = "no_signal";
    else if (now - last.observed_at < step.stalledAfterMinutes * MINUTE_MS) state = "active";
    else state = current?.id === step.id ? "stalled" : "idle";
    return baseView(step, last, state);
  });
  return { current_step: current?.id ?? null, steps: views };
}

export interface Gen5CycleView {
  number: number;
  /** 周回の記録の observed_at (Unix ミリ秒)。 */
  started_at: number;
}

/** CC-GEN5-DRIVE-02: 最後の `cc:gen5-cycle` から今の周回。 無い・読めなければ null。 */
export function judgeGen5Cycle(signals: readonly Gen5Signal[]): Gen5CycleView | null {
  let last: Gen5Signal | null = null;
  for (const signal of signals) {
    if (signal.source !== CC_SOURCE || signal.kind !== GEN5_CYCLE_KIND) continue;
    if (!last || newer(signal, last)) last = signal;
  }
  const number = last ? parseGen5CycleSummary(last.summary) : null;
  return last && number !== null ? { number, started_at: last.observed_at } : null;
}

/** 変更列か受付台帳を読めなかったとき。 空の成功 (no_signal) にしない。 */
export function unknownGen5Steps(steps: readonly Gen5StepDefinition[]): Gen5StepsJudgment {
  return { current_step: null, steps: steps.map((step) => baseView(step, null, "unknown")) };
}

function baseView(step: Gen5StepDefinition, last: Gen5Signal | null, state: Gen5StepState): Gen5StepView {
  return {
    id: step.id, name: step.name, owner: step.owner, signals: [...step.signals],
    last_event: last, state, stalled_after_minutes: step.stalledAfterMinutes,
  };
}

/** 再試遊の受付台帳の記録 (読み取りに要る列だけ)。 */
export interface MergeReturnFact {
  status: string;
  merge_commit_sha: string;
  branch: string;
  reason: string | null;
  observed_at: number;
}

/** CC-GEN5-STATUS-01: 受付台帳の最後の記録 → ステップ 7 / 8 のシグナル。 */
export function mergeReturnSignals(latest: { any: MergeReturnFact | null; queued: MergeReturnFact | null }): Gen5Signal[] {
  const toSignal = (record: MergeReturnFact, signal: string): Gen5Signal => ({
    seq: null,
    source: MERGE_RETURN_SOURCE,
    kind: signal.slice(MERGE_RETURN_SOURCE.length + 1),
    summary: `${record.status} ${record.merge_commit_sha.slice(0, 12)} (${record.branch})${record.reason ? `: ${record.reason}` : ""}`,
    observed_at: record.observed_at,
    received_at: record.observed_at,
  });
  const signals: Gen5Signal[] = [];
  if (latest.any) signals.push(toSignal(latest.any, MERGE_OBSERVED_SIGNAL));
  if (latest.queued) signals.push(toSignal(latest.queued, MERGE_QUEUED_SIGNAL));
  return signals;
}

/** CC-GEN5-STATUS-03: パスの :code → 登録コード。 決まらなければ null。 */
export function resolveGen5ProjectCode(raw: string, registered: readonly ProjectCodeCandidate[]): string | null {
  const code = resolvePlaytestProjectCode(raw, registered);
  return registered.some((row) => row.code === code) ? code : null;
}

/** CC-GEN5-STATUS-03: 変更列に保存された project_code のうち、 この登録コードに寄るもの (登録コード自身を含む)。 */
export function eventProjectAliases(
  code: string, storedCodes: readonly string[], registered: readonly ProjectCodeCandidate[],
): string[] {
  const aliases = new Set([code]);
  for (const stored of storedCodes) {
    if (resolvePlaytestProjectCode(stored, registered) === code) aliases.add(stored);
  }
  return [...aliases];
}

export type Gen5ServiceState = "running" | "stopped" | "crashed" | "unknown" | "not_registered";

export interface Gen5ServiceView {
  code: string;
  name: string | null;
  state: Gen5ServiceState;
  gen5_steps: Gen5StepId[];
}

/** CC-GEN5-STATUS-04: Excubitor の状態を Cc の語に写す。 */
export function gen5ServiceState(excubitorState: string | null | undefined): Gen5ServiceState {
  return excubitorState === "running" || excubitorState === "stopped" || excubitorState === "crashed"
    ? excubitorState : "unknown";
}

/** CC-GEN5-STATUS-04: 表のサービスだけを、 表の順で返す。 catalog に無ければ not_registered。 */
export function projectGen5Services(
  table: ReadonlyArray<{ code: string; steps: readonly Gen5StepId[] }>,
  services: ReadonlyArray<{ code: string; name: string; state: string }>,
): Gen5ServiceView[] {
  const byCode = new Map(services.map((service) => [service.code, service]));
  return table.map(({ code, steps }) => {
    const service = byCode.get(code);
    return {
      code,
      name: service?.name ?? null,
      state: service ? gen5ServiceState(service.state) : "not_registered",
      gen5_steps: [...steps],
    };
  });
}
