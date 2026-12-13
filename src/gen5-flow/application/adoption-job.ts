/**
 * Conflux の採用 (`cf:adoption`) から Actio のタスクを作る (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-05)。
 *
 * binding が無い・1 つに決まらないときは理由を記録して終える (ループは止めない、 人の作業を待たない)。
 * Actio に届かないときだけ回数つきで再試行する。
 */
import { gen5Digest, gen5EventKey } from "../domain/driver-keys.js";
import { GEN5_ACTIO_TASK_KIND } from "../domain/steps.js";
import type { Gen5ActioTaskWriter, Gen5EnabledProject, Gen5EventWriter, Gen5Job, Gen5StageLedger } from "./driver-ports.js";
import { transportRetryDelay, type Gen5JobOutcome } from "./job-outcome.js";

export const GEN5_ACTIO_TASK_FAILED_KIND = "gen5-actio-task-failed";
const MAX_ATTEMPTS = 10;
const TITLE_MAX = 200;

export class Gen5AdoptionJob {
  constructor(private readonly deps: { ledger: Gen5StageLedger; writer: Gen5EventWriter; actio: Gen5ActioTaskWriter }) {}

  async run(job: Gen5Job, project: Gen5EnabledProject): Promise<Gen5JobOutcome> {
    const origin = await this.deps.ledger.findEvent(job.origin_key);
    if (!origin) return { kind: "failed", reason: "元の採用の記録が変更列にありません" };
    const title = `採用: ${origin.summary}`.slice(0, TITLE_MAX);
    const description = [
      "Conflux で採用された試作を実装する (Gen5 ステップ 6、 Cc が採用の記録から作成)。",
      "",
      `- 採用の記録: ${origin.summary}`,
      `- 変更列の event_key: ${origin.event_key}`,
      ...(origin.target_key ? [`- 対象: ${origin.target_key}`] : []),
      ...(origin.ref_url ? [`- 参照: ${origin.ref_url}`] : []),
    ].join("\n");
    const result = await this.deps.actio.create(project, { sourceRef: `gen5-adoption-${gen5Digest(origin.event_key)}`, title, description });
    if (result.ok) {
      await this.deps.writer.record({
        event_key: gen5EventKey(GEN5_ACTIO_TASK_KIND, origin.event_key),
        kind: GEN5_ACTIO_TASK_KIND, project_code: project.code, target_key: origin.target_key, origin: "system",
        summary: `Actio にタスクを作りました (${result.taskId}): ${title}`.slice(0, 1_900),
      });
      return { kind: "done", payload: JSON.stringify({ taskId: result.taskId }) };
    }
    const attempts = job.attempts + 1;
    if (result.retryable && attempts < MAX_ATTEMPTS) {
      return { kind: "retry", reason: result.reason, delayMs: transportRetryDelay(attempts), countAttempt: true };
    }
    await this.deps.writer.record({
      event_key: gen5EventKey(GEN5_ACTIO_TASK_FAILED_KIND, origin.event_key),
      kind: GEN5_ACTIO_TASK_FAILED_KIND, project_code: project.code, target_key: origin.target_key, origin: "system",
      summary: `Actio のタスクを作れませんでした: ${result.reason}`.slice(0, 1_900),
    });
    return { kind: "failed", reason: result.reason };
  }
}
