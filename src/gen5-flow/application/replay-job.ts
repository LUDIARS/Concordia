/**
 * マージ後の再試遊を Cc がローカルで起動する (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-07)。
 *
 * プロジェクトの `replay` の argv をシェル無しで起動し、 終わるか時間切れまで待つ。 同時 1 本はジョブの走らせ手が守る。
 * 試遊の結果は Ingenium が従来どおり `ig:playtest-review` で返し、 それがステップ 1 (周回 +1) になる。
 * ここは起動 (`cc:gen5-replay-started`) と終わり方 (`cc:gen5-replay-finished`、 シグナルではない) を積むだけ。
 */
import { gen5EventKey } from "../domain/driver-keys.js";
import { GEN5_REPLAY_STARTED_KIND } from "../domain/steps.js";
import type { Gen5EnabledProject, Gen5EventWriter, Gen5Job, Gen5ReplayLauncher, Gen5ReplayOutcome } from "./driver-ports.js";
import type { Gen5JobOutcome } from "./job-outcome.js";

export const GEN5_REPLAY_FINISHED_KIND = "gen5-replay-finished";

export interface Gen5ReplayPayload {
  merge_commit_sha: string;
  branch: string;
}

export function gen5ReplayOutcomeSummary(outcome: Gen5ReplayOutcome): string {
  if (outcome.error) return `再試遊を起動できませんでした: ${outcome.error}`;
  if (outcome.timedOut) return "再試遊が時間切れで止められました";
  return `再試遊が終わりました (exit ${outcome.exitCode ?? "不明"})`;
}

export class Gen5ReplayJob {
  constructor(private readonly deps: { writer: Gen5EventWriter; launcher: Gen5ReplayLauncher }) {}

  async run(job: Gen5Job, project: Gen5EnabledProject, signal: AbortSignal): Promise<Gen5JobOutcome> {
    const replay = project.config.replay;
    if (!replay) return { kind: "failed", reason: "replay の設定がありません" };
    const target = readPayload(job.payload);
    const label = target ? `${target.merge_commit_sha.slice(0, 12)} (${target.branch})` : job.origin_key;
    // 再起動で同じジョブをやり直したときも起動の記録を残す (attempts で区別する)。
    const attempt = String(job.attempts);
    await this.deps.writer.record({
      event_key: gen5EventKey(GEN5_REPLAY_STARTED_KIND, job.key, attempt),
      kind: GEN5_REPLAY_STARTED_KIND, project_code: project.code, target_key: null, origin: "system",
      summary: `再試遊を起動しました: ${label} / ${replay.command} ${replay.args.join(" ")}`.slice(0, 1_900),
    });
    const outcome = await this.deps.launcher.run(replay, signal);
    await this.deps.writer.record({
      event_key: gen5EventKey(GEN5_REPLAY_FINISHED_KIND, job.key, attempt),
      kind: GEN5_REPLAY_FINISHED_KIND, project_code: project.code, target_key: null, origin: "system",
      summary: `${gen5ReplayOutcomeSummary(outcome)}: ${label}`.slice(0, 1_900),
    });
    return outcome.error === null && !outcome.timedOut && outcome.exitCode === 0
      ? { kind: "done" }
      : { kind: "failed", reason: gen5ReplayOutcomeSummary(outcome), payload: job.payload };
  }
}

function readPayload(payload: string | null): Gen5ReplayPayload | null {
  if (!payload) return null;
  try {
    const value = JSON.parse(payload) as Partial<Gen5ReplayPayload>;
    return typeof value.merge_commit_sha === "string" && typeof value.branch === "string"
      ? { merge_commit_sha: value.merge_commit_sha, branch: value.branch } : null;
  } catch {
    return null;
  }
}
