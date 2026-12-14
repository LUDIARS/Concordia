/**
 * Gen5 の送り手の入口 (spec/feature/gen5-flow-driver.md 契約 C2)。
 *
 * 変更列に入った記録・受付台帳の記録・Revisor への提出と終局通知を受け、 Gen5 が有効なプロジェクトなら:
 * - 段階の切り替わりと周回を積む (Gen5StageTracker)
 * - `di:improvement_proposal` → `cc:gen5-proposal` を積み、 振り分けジョブを作る
 * - `cf:adoption` → Actio のタスクを作るジョブ
 * - 受付台帳の queued → 再試遊のジョブ (replay の設定があれば)
 * - Revisor への提出 → `cc:gen5-review-started`、 終局通知 → `cc:gen5-review-verdict`
 * 人が入れた記録 (origin human) も同じに扱う: 積まれた事実として段階を進めるだけで、 ループはそれを待たない。
 *
 * 観測は 1 本の列で順に処理する (段階の読みと書きの間に別の観測を挟まない)。 失敗は運用ログに残し、 呼び手へ投げない
 * (記録を受け付けた側の処理を Gen5 の都合で失敗させない)。
 */
import { gen5EventKey, gen5JobKey, mergeReturnOriginKey, type Gen5JobKind } from "../domain/driver-keys.js";
import { gen5ReviewVerdictSummary, readGen5ReviewVerdict } from "../domain/review.js";
import {
  CC_SOURCE, GEN5_ACTIO_TASK_KIND, GEN5_PROPOSAL_KIND, GEN5_REVIEW_STARTED_KIND, GEN5_REVIEW_VERDICT_KIND, MERGE_RETURN_SOURCE,
} from "../domain/steps.js";
import type { Gen5EventWriter, Gen5JobStore, Gen5ObservedEvent, Gen5ProjectDirectory } from "./driver-ports.js";
import { gen5ProposalSummary } from "./proposal-job.js";
import type { Gen5StageTracker } from "./stage-tracker.js";

export interface Gen5MergeReturnFact {
  observation_key: string;
  project_code: string;
  merge_commit_sha: string;
  branch: string;
  status: string;
}

export interface Gen5SubmittedReview {
  id: string;
  number: number;
  repository: string;
  headRef: string;
  headSha?: string;
}

export class Gen5Driver {
  private chain: Promise<void> = Promise.resolve();

  constructor(private readonly deps: {
    projects: Gen5ProjectDirectory;
    tracker: Pick<Gen5StageTracker, "observe">;
    writer: Gen5EventWriter;
    jobs: Pick<Gen5JobStore, "enqueue">;
    now: () => number;
    /** ジョブを積んだら走らせ手を起こす (待たずに返る)。 */
    wake: () => void;
    warn: (message: string, detail?: Record<string, unknown>) => void;
  }) {}

  /** 変更列に記録が入った (外部 ingest・Cc 内部の記録の両方)。 */
  onEvent(event: Gen5ObservedEvent): void {
    this.enqueue("event", () => this.handleEvent(event));
  }

  /** 再試遊の受付台帳に記録が入った。 */
  onMergeReturn(record: Gen5MergeReturnFact): void {
    this.enqueue("merge-return", () => this.handleMergeReturn(record));
  }

  /** Revisor へローカル PR を提出した (審査の開始)。 */
  onReviewSubmitted(pullRequest: Gen5SubmittedReview): void {
    this.enqueue("review-submitted", () => this.handleReviewSubmitted(pullRequest));
  }

  /** セッションへ inject が届いた。 Revisor の終局通知だけを拾う。 */
  onInject(source: string | null, text: string, ts: number): void {
    const verdict = readGen5ReviewVerdict(source, text);
    if (!verdict) return;
    this.enqueue("review-verdict", async () => {
      const project = this.deps.projects.byRepository(verdict.repository);
      if (!project) return;
      await this.deps.writer.record({
        event_key: gen5EventKey(GEN5_REVIEW_VERDICT_KIND, `${verdict.repository}#${verdict.number}`, `${verdict.kind}:${ts}`),
        kind: GEN5_REVIEW_VERDICT_KIND, project_code: project.code, target_key: null, origin: "system",
        summary: gen5ReviewVerdictSummary(verdict),
      });
    });
  }

  /** テストと停止のため: 積んだ観測が処理し終わるのを待つ。 */
  idle(): Promise<void> {
    return this.chain;
  }

  private enqueue(label: string, work: () => Promise<void>): void {
    this.chain = this.chain.then(work).catch((error) => {
      this.deps.warn("gen5 driver observation failed", { label, error: error instanceof Error ? error.message : String(error) });
    });
  }

  private async handleEvent(event: Gen5ObservedEvent): Promise<void> {
    const project = this.deps.projects.byCode(event.project_code);
    if (!project) return;
    await this.deps.tracker.observe({ originKey: event.event_key, projectCode: project.code, source: event.source, kind: event.kind });
    const key = `${event.source}:${event.kind}`;
    if (key === "di:improvement_proposal") {
      await this.deps.writer.record({
        event_key: gen5EventKey(GEN5_PROPOSAL_KIND, event.event_key),
        kind: GEN5_PROPOSAL_KIND, project_code: project.code, target_key: event.target_key, origin: "system",
        summary: gen5ProposalSummary(event.summary),
      });
      await this.addJob("proposal", project.code, event.event_key);
    } else if (key === "cf:adoption") {
      await this.addJob("adoption", project.code, event.event_key);
    } else if (key === `${CC_SOURCE}:${GEN5_ACTIO_TASK_KIND}`) {
      // Cc が Actio に作ったタスクは Cc が実装させる (D21・D28、 CC-GEN5-DRIVE-09)。
      await this.addJob("implement", project.code, event.event_key);
    }
  }

  private async handleMergeReturn(record: Gen5MergeReturnFact): Promise<void> {
    const project = this.deps.projects.byCode(record.project_code);
    if (!project) return;
    const kind = record.status === "queued" ? "queued" : "observed";
    await this.deps.tracker.observe({
      originKey: mergeReturnOriginKey(record.observation_key, record.status), projectCode: project.code,
      source: MERGE_RETURN_SOURCE, kind,
    });
    if (kind !== "queued" || !project.config.replay) return;
    await this.addJob("replay", project.code, `${project.code}:${record.merge_commit_sha}`,
      JSON.stringify({ merge_commit_sha: record.merge_commit_sha, branch: record.branch }));
  }

  private async handleReviewSubmitted(pullRequest: Gen5SubmittedReview): Promise<void> {
    const project = this.deps.projects.byRepository(pullRequest.repository);
    if (!project) return;
    await this.deps.writer.record({
      event_key: gen5EventKey(GEN5_REVIEW_STARTED_KIND, pullRequest.id, pullRequest.headSha ?? String(this.deps.now())),
      kind: GEN5_REVIEW_STARTED_KIND, project_code: project.code, target_key: null, origin: "system",
      summary: `Revisor へローカル PR を提出しました: ${pullRequest.repository}#${pullRequest.number} (${pullRequest.headRef})`,
    });
  }

  private async addJob(kind: Gen5JobKind, projectCode: string, originKey: string, payload?: string): Promise<void> {
    const created = await this.deps.jobs.enqueue({
      key: gen5JobKey(kind, originKey), kind, project_code: projectCode, origin_key: originKey, payload: payload ?? null,
    }, this.deps.now());
    if (created) this.deps.wake();
  }
}
