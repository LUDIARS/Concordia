/**
 * Gen5 の流れの状態を読む use case (spec/feature/gen5-flow-status.md 契約 C1)。
 *
 * 3 つの源 (変更列と受付台帳・Excubitor・Actio) を並行して独立に読み、 失敗した源だけ error に理由を入れる。
 * 失敗を空の成功に変えない (CC-INV-04)。 読むだけで、 どの状態も書き換えない。
 */
import { GEN5_SERVICES, GEN5_STEPS } from "../domain/steps.js";
import {
  judgeGen5Cycle, judgeGen5Steps, projectGen5Services, resolveGen5ProjectCode, unknownGen5Steps,
  type Gen5CycleView, type Gen5ServiceView, type Gen5StepView,
} from "../domain/status.js";
import {
  Gen5SourceFailure,
  type Gen5ActioTask, type Gen5ActioTaskSource, type Gen5ProjectRegistry, type Gen5ServiceSource,
  type Gen5SignalSource, type Gen5SourceError, type Gen5SourceErrorCode,
} from "./ports.js";

export interface Gen5ProjectStatus {
  project_code: string;
  generated_at: number;
  current_step: number | null;
  /** 今の周回。 まだ周回が始まっていない・変更列を読めなければ null。 */
  cycle: Gen5CycleView | null;
  signals_error: Gen5SourceError | null;
  steps: Gen5StepView[];
  services: { items: Gen5ServiceView[]; error: Gen5SourceError | null };
  actio: { tasks: Gen5ActioTask[]; truncated: boolean; error: Gen5SourceError | null };
}

export interface Gen5StatusDeps {
  projects: Gen5ProjectRegistry;
  signals: Gen5SignalSource;
  services: Gen5ServiceSource;
  actio: Gen5ActioTaskSource;
  now: () => number;
  /** 源の失敗を運用ログに残す (理由の code だけ。 本文・資格情報は渡さない)。 */
  warn?: (source: string, code: Gen5SourceErrorCode) => void;
}

const FALLBACK_MESSAGE: Record<Gen5SourceErrorCode, string> = {
  signals_unavailable: "変更列か再試遊の受付台帳を読めませんでした",
  excubitor_unavailable: "Excubitor からサービスの一覧を読めませんでした",
  actio_binding_missing: "このプロジェクトの Actio の紐付けがありません",
  actio_binding_ambiguous: "このプロジェクトの Actio の紐付けが 1 つに決まりません",
  actio_unavailable: "Actio からタスクを読めませんでした",
};

/** 例外 → 外へ出してよい理由。 Gen5SourceFailure 以外の文言 (応答本文や内部の詳細を含みうる) は出さない。 */
export function toSourceError(error: unknown, fallback: Gen5SourceErrorCode): Gen5SourceError {
  if (error instanceof Gen5SourceFailure) return { code: error.code, message: error.message };
  return { code: fallback, message: FALLBACK_MESSAGE[fallback] };
}

export class Gen5StatusService {
  constructor(private readonly deps: Gen5StatusDeps) {}

  /** 未登録のコードは null (HTTP では 404)。 */
  async projectStatus(rawCode: string): Promise<Gen5ProjectStatus | null> {
    const registered = this.deps.projects.list();
    const code = resolveGen5ProjectCode(rawCode, registered);
    if (code === null) return null;
    const projectName = registered.find((row) => row.code === code)!.project;

    const [signals, services, actio] = await Promise.allSettled([
      this.deps.signals.signals(code, registered),
      this.deps.services.services(),
      this.deps.actio.openTasks(code, projectName),
    ]);
    const now = this.deps.now();

    const judgment = signals.status === "fulfilled" ? judgeGen5Steps(GEN5_STEPS, signals.value, now) : unknownGen5Steps(GEN5_STEPS);
    const signalsError = signals.status === "rejected" ? this.failed("signals", signals.reason, "signals_unavailable") : null;
    const servicesError = services.status === "rejected" ? this.failed("services", services.reason, "excubitor_unavailable") : null;
    const actioError = actio.status === "rejected" ? this.failed("actio", actio.reason, "actio_unavailable") : null;

    return {
      project_code: code,
      generated_at: now,
      current_step: judgment.current_step,
      cycle: signals.status === "fulfilled" ? judgeGen5Cycle(signals.value) : null,
      signals_error: signalsError,
      steps: judgment.steps,
      services: {
        items: services.status === "fulfilled" ? projectGen5Services(GEN5_SERVICES, services.value) : [],
        error: servicesError,
      },
      actio: actio.status === "fulfilled"
        ? { tasks: actio.value.tasks, truncated: actio.value.truncated, error: null }
        : { tasks: [], truncated: false, error: actioError },
    };
  }

  private failed(source: string, reason: unknown, fallback: Gen5SourceErrorCode): Gen5SourceError {
    const error = toSourceError(reason, fallback);
    this.deps.warn?.(source, error.code);
    return error;
  }
}
