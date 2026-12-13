/**
 * 段階の切り替わりと周回を変更列へ積む (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-02)。
 *
 * 前の段階と周回番号は最後に積んだ `cc:gen5-stage` / `cc:gen5-cycle` から読む (別表を持たない)。
 * 記録のキーは元の出来事から決まるので、 同じ元の出来事を 2 度渡しても二重に積まない・数えない。
 * 呼び手 (Gen5Driver) が 1 本の列で順に呼ぶ前提 (前の段階の読みと書きの間に別の観測を挟まない)。
 */
import { decideGen5Transition, gen5CycleSummary, gen5StageSummary, parseGen5CycleSummary, parseGen5StageSummary } from "../domain/cycle.js";
import { gen5EventKey } from "../domain/driver-keys.js";
import { GEN5_CYCLE_KIND, GEN5_STAGE_KIND, stepOfSignal, type Gen5StepId } from "../domain/steps.js";
import type { Gen5EventWriter, Gen5StageLedger } from "./driver-ports.js";

export interface Gen5StageObservation {
  /** 元の出来事のキー (変更列の event_key、 受付台帳なら観測キー由来)。 */
  originKey: string;
  projectCode: string;
  source: string;
  kind: string;
}

export interface Gen5StageResult {
  step: Gen5StepId | null;
  stage: { from: Gen5StepId | null; to: Gen5StepId } | null;
  cycle: number | null;
}

export class Gen5StageTracker {
  constructor(private readonly deps: { ledger: Gen5StageLedger; writer: Gen5EventWriter }) {}

  async observe(observation: Gen5StageObservation): Promise<Gen5StageResult> {
    const step = stepOfSignal(observation.source, observation.kind);
    if (step === null) return { step, stage: null, cycle: null };
    const stageKey = gen5EventKey(GEN5_STAGE_KIND, observation.originKey);
    // 同じ元の出来事を既に処理した (再送・再起動後の再観測)。
    if (await this.deps.ledger.hasEvent(stageKey)) return { step, stage: null, cycle: null };

    const [stageSummary, cycleSummary] = await Promise.all([
      this.deps.ledger.latestSummary(observation.projectCode, GEN5_STAGE_KIND),
      this.deps.ledger.latestSummary(observation.projectCode, GEN5_CYCLE_KIND),
    ]);
    const previousStep = stageSummary === null ? null : parseGen5StageSummary(stageSummary);
    const currentCycle = cycleSummary === null ? null : parseGen5CycleSummary(cycleSummary);
    const transition = decideGen5Transition({ previousStep, currentCycle, nextStep: step });
    if (!transition.stage) return { step, stage: null, cycle: null };

    // 周回を先に積む: 段階の記録が「処理済み」の印なので、 間で止まっても次の観測で周回を数え直せる。
    if (transition.cycle !== null) {
      await this.deps.writer.record({
        event_key: gen5EventKey(GEN5_CYCLE_KIND, observation.originKey),
        kind: GEN5_CYCLE_KIND,
        project_code: observation.projectCode,
        target_key: null,
        origin: "system",
        summary: gen5CycleSummary(transition.cycle, transition.stage.from),
      });
    }
    await this.deps.writer.record({
      event_key: stageKey,
      kind: GEN5_STAGE_KIND,
      project_code: observation.projectCode,
      target_key: null,
      origin: "system",
      summary: gen5StageSummary(transition.stage.from, transition.stage.to),
    });
    return { step, ...transition };
  }
}
