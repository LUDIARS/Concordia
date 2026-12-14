/**
 * Cc が Actio に作ったタスクを、 Cc が実装させる (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-09、 D21・D28)。
 *
 * 元の記録は Cc が積んだ `cc:gen5-actio-task`。 Cc がセッションを起こし、 セッションは Cc の手順で
 * Revisor へローカル PR を出す (提出は Cc を通るので `cc:gen5-review-started` が積まれる)。 審査で不可が返れば、
 * Revisor の終局通知がそのセッションへ届き、 セッションが直す (Cc の inject 経由)。
 *
 * 起動は T9a を通す。 断られたら理由を `cc:gen5-implement-refused` に積んで終える (個人ログインへ落とさない、
 * ループは止めない)。 起動できなかったときだけ回数つきで再試行する。
 * Actio が自分でタスクを引いて実装する経路 (自律スプリント・dots) は D21 の例外で、 ここでは触らない。
 */
import { gen5Digest, gen5EventKey } from "../domain/driver-keys.js";
import { GEN5_IMPLEMENT_STARTED_KIND } from "../domain/steps.js";
import type { Gen5EnabledProject, Gen5EventWriter, Gen5ImplementLauncher, Gen5Job, Gen5StageLedger } from "./driver-ports.js";
import { transportRetryDelay, type Gen5JobOutcome } from "./job-outcome.js";

export const GEN5_IMPLEMENT_REFUSED_KIND = "gen5-implement-refused";
export const GEN5_IMPLEMENT_FAILED_KIND = "gen5-implement-failed";
const MAX_ATTEMPTS = 5;
const SUMMARY_MAX = 1_900;

/** `cc:gen5-actio-task` の summary から Actio のタスク ID を読む (adoption-job.ts の書式)。 */
export function readGen5ActioTaskId(summary: string): string | null {
  const match = /^Actio にタスクを作りました \(([^)\s]+)\)/.exec(summary);
  return match ? match[1]! : null;
}

/** 元の記録から決まる作業ブランチ (同じ記録からは同じ名前)。 */
export function gen5ImplementBranch(originKey: string): string {
  return `gen5/implement-${gen5Digest(originKey).slice(0, 12)}`;
}

export function gen5ImplementPrompt(input: { projectCode: string; taskId: string | null; summary: string; target: string | null; branch: string }): string {
  return [
    `Gen5 ループのステップ 7: Cc が Actio に作ったタスクを実装してください (対象プロジェクト ${input.projectCode}、 作業ブランチ ${input.branch})。`,
    "通常のハーネスと審査手順に従ってください。 ローカル PR は Cc の手順で Revisor へ出してください (Revisor の CLI で直接出さない。 Cc を通らない提出は Gen5 の記録に残らない)。",
    "審査で不可が返ったら、 届いた通知に従ってこのセッションで直してください。",
    "",
    `- Actio のタスク: ${input.taskId ?? "(ID 不明)"}`,
    `- タスクの記録: ${input.summary}`,
    ...(input.target ? [`- 対象: ${input.target}`] : []),
  ].join("\n");
}

export class Gen5ImplementJob {
  constructor(private readonly deps: {
    ledger: Gen5StageLedger;
    writer: Gen5EventWriter;
    launcher: Gen5ImplementLauncher;
    /** T9a に名乗る名前 (ソロモードだけ、 domain/mode.ts)。 */
    personalProduct: string | null;
  }) {}

  async run(job: Gen5Job, project: Gen5EnabledProject): Promise<Gen5JobOutcome> {
    const origin = await this.deps.ledger.findEvent(job.origin_key);
    if (!origin) return { kind: "failed", reason: "元の Actio のタスクの記録が変更列にありません" };
    const taskId = readGen5ActioTaskId(origin.summary);
    const branch = gen5ImplementBranch(origin.event_key);
    const prompt = gen5ImplementPrompt({ projectCode: project.code, taskId, summary: origin.summary, target: origin.target_key, branch });
    const result = await this.deps.launcher.launch(project, { branch, prompt, personalProduct: this.deps.personalProduct });
    if (result.ok) {
      await this.record(project, origin.event_key, origin.target_key, GEN5_IMPLEMENT_STARTED_KIND,
        `実装のセッションを起こしました (${result.branch}${taskId ? `、 Actio ${taskId}` : ""})`);
      return { kind: "done", payload: JSON.stringify({ taskId, branch: result.branch }) };
    }
    if (result.kind === "refused") {
      await this.record(project, origin.event_key, origin.target_key, GEN5_IMPLEMENT_REFUSED_KIND,
        `実装のセッションは T9a で起こせませんでした: ${result.reason}`);
      return { kind: "failed", reason: result.reason };
    }
    const attempts = job.attempts + 1;
    if (result.kind === "unavailable" && attempts < MAX_ATTEMPTS) {
      return { kind: "retry", reason: result.reason, delayMs: transportRetryDelay(attempts), countAttempt: true };
    }
    await this.record(project, origin.event_key, origin.target_key, GEN5_IMPLEMENT_FAILED_KIND,
      `実装のセッションを起こせませんでした: ${result.reason}`);
    return { kind: "failed", reason: result.reason };
  }

  private async record(project: Gen5EnabledProject, originKey: string, target: string | null, kind: string, summary: string): Promise<void> {
    await this.deps.writer.record({
      event_key: gen5EventKey(kind, originKey), kind, project_code: project.code, target_key: target, origin: "system",
      summary: summary.slice(0, SUMMARY_MAX),
    });
  }
}
