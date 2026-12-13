/**
 * 改善提案の振り分けから Conflux への中継まで (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-04/05)。
 *
 * 段の順: po-triage (振り分け) → tide-close (閉じる候補) → [route なら] tide-open (無い潮流を開く)
 * → spec-sync (Praeforma へ仕様を同期し、 結果を待つ) → Conflux へ中継。
 * 各段の結果はジョブの payload に残し、 再試行では済んだ段を飛ばす (振り分け直さない・二重に閉じない)。
 * 人の承認は待たない。 Calliope が T9a で断られたとき・Praeforma が失敗したときは中継せず保留にし、 理由を積む。
 */
import {
  GEN5_CALLIOPE_MAX_ATTEMPTS, closableTides, type Gen5CalliopeSkillName, type Gen5PoRoute, type Gen5PoTriage,
} from "../domain/calliope-skills.js";
import { gen5EventKey, gen5ProposalId } from "../domain/driver-keys.js";
import { GEN5_RELAYED_KIND, GEN5_TRIAGE_KIND } from "../domain/steps.js";
import type {
  Gen5Calliope, Gen5CalliopeResult, Gen5ConfluxPort, Gen5EnabledProject, Gen5EventInput, Gen5EventWriter, Gen5Job,
  Gen5ObservedEvent, Gen5ProposalProgress, Gen5SpecSyncPort, Gen5StageLedger, Gen5TideView, Gen5UxSource, Gen5UxSourceReader,
} from "./driver-ports.js";
import { transportRetryDelay, type Gen5JobOutcome } from "./job-outcome.js";

/** 記録の種類 (`cc:gen5-triage` と `cc:gen5-relayed` 以外はステップのシグナルではない)。 */
export const GEN5_TRIAGE_FAILED_KIND = "gen5-triage-failed";
export const GEN5_TIDE_OPENED_KIND = "gen5-tide-opened";
export const GEN5_TIDE_CLOSED_KIND = "gen5-tide-closed";
export const GEN5_TIDE_CLOSE_FAILED_KIND = "gen5-tide-close-failed";
export const GEN5_SPEC_SYNCED_KIND = "gen5-spec-synced";
export const GEN5_SPEC_SYNC_HELD_KIND = "gen5-spec-sync-held";
export const GEN5_RELAY_DEFERRED_KIND = "gen5-relay-deferred";
export const GEN5_RELAY_REJECTED_KIND = "gen5-relay-rejected";

/** T9a で断られたときに次に試すまでの間 (別アカウントのキーが入るのを待つ)。 */
export const GEN5_REFUSED_RETRY_MS = 30 * 60_000;
/** 形の合わない出力・生成の失敗の次の試行までの間。 */
const CALLIOPE_RETRY_MS = 60_000;
/** Praeforma の同期に失敗したときの次の試行までの間。 */
const SPEC_SYNC_RETRY_MS = 10 * 60_000;
/** Conflux の枠 (variant_capacity_reached) が空くのを待つ間。 */
const CAPACITY_RETRY_MS = 30 * 60_000;
/** Conflux に届かない失敗を何回まで重ねるか。 */
const TRANSPORT_MAX_ATTEMPTS = 20;

const SUMMARY_MAX = 1_900;
const clip = (text: string, max = SUMMARY_MAX): string => (text.length > max ? `${text.slice(0, max - 1)}…` : text);

/** payload の形。 failures は今の段で重ねた失敗の回数 (段が進むと 0 に戻す)。 */
interface Progress extends Omit<Gen5ProposalProgress, "triage"> {
  triage: Gen5PoTriage | null;
  failures: number;
}

const EMPTY: Progress = { triage: null, closed: false, tide_ready: false, spec: null, failures: 0 };

type Step = { next: Progress } | { stop: Gen5JobOutcome };

export class Gen5ProposalJob {
  constructor(private readonly deps: {
    ledger: Gen5StageLedger;
    writer: Gen5EventWriter;
    conflux: Gen5ConfluxPort;
    calliope: Gen5Calliope;
    uxSources: Gen5UxSourceReader;
    specs: Gen5SpecSyncPort;
  }) {}

  async run(job: Gen5Job, project: Gen5EnabledProject): Promise<Gen5JobOutcome> {
    const origin = await this.deps.ledger.findEvent(job.origin_key);
    if (!origin) return { kind: "failed", reason: "元の改善提案が変更列にありません" };
    const context = new JobContext(this.deps, project, origin);
    let progress = readProgress(job.payload);

    const steps: Array<(p: Progress) => Promise<Step>> = [
      (p) => this.triage(context, p),
      (p) => this.close(context, p),
      (p) => this.openTide(context, p),
      (p) => this.syncSpec(context, p),
    ];
    for (const step of steps) {
      const result = await step(progress);
      if ("stop" in result) return result.stop;
      progress = result.next;
    }
    if (!progress.triage || progress.triage.action === "drop") return { kind: "done", payload: JSON.stringify(progress) };
    return this.relay(job, context, progress.triage, progress);
  }

  private async triage(context: JobContext, progress: Progress): Promise<Step> {
    if (progress.triage) return { next: progress };
    const result = await this.deps.calliope.run("po-triage", [
      { heading: "改善提案", body: context.proposalText() },
      { heading: "Conflux の既存の潮流 (状態つき)", body: await context.tidesText() },
      { heading: "UX 基準", body: await context.uxText() },
    ]);
    if (!result.ok) return this.calliopeFailed(context, progress, "po-triage", result);
    await context.record({ kind: GEN5_TRIAGE_KIND, origin: "ai", summary: triageSummary(result.value) });
    return { next: { ...progress, triage: result.value, failures: 0 } };
  }

  private async close(context: JobContext, progress: Progress): Promise<Step> {
    if (progress.closed || !progress.triage) return { next: progress };
    const result = await this.deps.calliope.run("tide-close", [
      { heading: "振り分けの結果", body: JSON.stringify(progress.triage, null, 1) },
      { heading: "Conflux の既存の潮流 (状態つき)", body: await context.tidesText() },
      { heading: "UX 基準", body: await context.uxText() },
    ]);
    if (!result.ok) {
      // 閉じる判断が出せなくても振り分けの中継は止めない (形が合わないのが続いたときだけ。 T9a の拒否は保留)。
      if (result.kind === "invalid" && progress.failures + 1 >= GEN5_CALLIOPE_MAX_ATTEMPTS) {
        await context.record({ kind: GEN5_TIDE_CLOSE_FAILED_KIND, origin: "system", suffix: "skill",
          summary: `閉じる候補を決められませんでした (${result.reason})。 閉じずに進めます` });
        return { next: { ...progress, closed: true, failures: 0 } };
      }
      return this.calliopeFailed(context, progress, "tide-close", result);
    }
    for (const tide of closableTides(result.value, progress.triage)) {
      let closed: Awaited<ReturnType<Gen5ConfluxPort["closeTide"]>>;
      try {
        closed = await this.deps.conflux.closeTide(context.project.config.conflux_project, tide.slug, tide.reason);
      } catch {
        closed = { ok: false, message: "Conflux に届きませんでした" };
      }
      await context.record({
        kind: closed.ok ? GEN5_TIDE_CLOSED_KIND : GEN5_TIDE_CLOSE_FAILED_KIND, origin: "ai", suffix: tide.slug,
        target_key: `tide:${tide.slug}`.slice(0, 200),
        summary: closed.ok ? `潮流 ${tide.slug} を閉じました: ${tide.reason}`
          : `潮流 ${tide.slug} を閉じられませんでした (${closed.message}): ${tide.reason}`,
      });
    }
    return { next: { ...progress, closed: true, failures: 0 } };
  }

  private async openTide(context: JobContext, progress: Progress): Promise<Step> {
    const triage = progress.triage;
    if (progress.tide_ready || !triage || triage.action !== "route") return { next: progress };
    const tides = await context.tides();
    if (tides?.some((tide) => tide.slug === triage.target_tide)) return { next: { ...progress, tide_ready: true, failures: 0 } };
    const result = await this.deps.calliope.run("tide-open", [
      { heading: "振り分けの結果", body: JSON.stringify(triage, null, 1) },
      { heading: "改善提案", body: context.proposalText() },
      { heading: "UX 基準", body: await context.uxText() },
    ]);
    if (!result.ok) return this.calliopeFailed(context, progress, "tide-open", result);
    let opened: Awaited<ReturnType<Gen5ConfluxPort["openTide"]>>;
    try {
      opened = await this.deps.conflux.openTide(context.project.config.conflux_project,
        { slug: triage.target_tide, title: result.value.title, concept: result.value.concept });
    } catch {
      opened = { ok: false, message: "Conflux に届きませんでした" };
    }
    if (!opened.ok) return this.transportFailed(progress, `潮流を開けませんでした: ${opened.message}`);
    await context.record({ kind: GEN5_TIDE_OPENED_KIND, origin: "ai", target_key: `tide:${triage.target_tide}`.slice(0, 200),
      summary: `潮流 ${triage.target_tide} (${result.value.title}) を開きました: ${result.value.concept}` });
    return { next: { ...progress, tide_ready: true, failures: 0 } };
  }

  /** 仕様の同期は同期的: Praeforma の結果を待ち、 成功してから中継へ進む。 失敗なら中継せず保留。 */
  private async syncSpec(context: JobContext, progress: Progress): Promise<Step> {
    const triage = progress.triage;
    if (progress.spec || !triage || triage.action !== "route") return { next: progress };
    const result = await this.deps.calliope.run("spec-sync", [
      { heading: "振り分けの結果", body: JSON.stringify(triage, null, 1) },
      { heading: "改善提案", body: context.proposalText() },
      { heading: "UX 基準", body: await context.uxText() },
    ]);
    if (!result.ok) return this.calliopeFailed(context, progress, "spec-sync", result);
    const content = `# ${result.value.title}\n\n${result.value.content.trim()}\n\n## 根拠\n${result.value.rationale}\n\n`
      + `(Gen5 ステップ 4、 Cc が改善提案 ${context.origin.event_key} から作成)`;
    let synced: Awaited<ReturnType<Gen5SpecSyncPort["sync"]>>;
    try {
      synced = await this.deps.specs.sync(context.project.config.praeforma_project,
        { sourceEventId: gen5ProposalId(context.origin.event_key), content });
    } catch {
      synced = { ok: false, reason: "Praeforma に届きませんでした" };
    }
    if (!synced.ok) {
      await context.record({ kind: GEN5_SPEC_SYNC_HELD_KIND, origin: "system", suffix: synced.reason,
        summary: `Praeforma への仕様の同期が済まないので中継を保留します: ${synced.reason}` });
      return { stop: { kind: "retry", reason: `spec_sync: ${synced.reason}`, delayMs: SPEC_SYNC_RETRY_MS, countAttempt: false,
        payload: JSON.stringify(progress) } };
    }
    await context.record({ kind: GEN5_SPEC_SYNCED_KIND, origin: "ai",
      summary: `Praeforma へ仕様の変更案を同期しました (断片 ${synced.fragmentId}、 再構築案 ${synced.reconstructionId}、 ${synced.changeCount} 件): ${result.value.title}` });
    return { next: { ...progress, spec: { title: result.value.title, fragmentId: synced.fragmentId, reconstructionId: synced.reconstructionId }, failures: 0 } };
  }

  private async relay(job: Gen5Job, context: JobContext, triage: Gen5PoTriage, progress: Progress): Promise<Gen5JobOutcome> {
    const route = triage as Gen5PoRoute;
    const payload = JSON.stringify(progress);
    let result: Awaited<ReturnType<Gen5ConfluxPort["propose"]>>;
    try {
      result = await this.deps.conflux.propose({
        proposalId: gen5ProposalId(context.origin.event_key),
        projectCode: context.project.config.conflux_project,
        title: route.title,
        summary: route.summary,
        evidence: [
          `cc-event:${context.origin.event_key}`,
          `UX 根拠: ${route.ux_rationale}`,
          ...(progress.spec ? [`praeforma-fragment:${progress.spec.fragmentId}`] : []),
        ],
        targetTide: route.target_tide,
      });
    } catch {
      const attempts = job.attempts + 1;
      if (attempts >= TRANSPORT_MAX_ATTEMPTS) return { kind: "failed", reason: "Conflux に届きませんでした", payload };
      return { kind: "retry", reason: "Conflux に届きませんでした", delayMs: transportRetryDelay(attempts), countAttempt: true, payload };
    }
    switch (result.kind) {
      case "created":
      case "resent":
        await context.record({ kind: GEN5_RELAYED_KIND, origin: "ai",
          summary: `Conflux の潮流 ${route.target_tide} へ中継しました (${result.kind === "created" ? "新規" : "再送"}): ${route.title}` });
        return { kind: "done", payload };
      case "capacity_reached":
        await context.record({ kind: GEN5_RELAY_DEFERRED_KIND, origin: "system",
          summary: `Conflux の試作枠が埋まっているので後で再送します (潮流 ${route.target_tide}): ${result.message}` });
        return { kind: "retry", reason: "variant_capacity_reached", delayMs: CAPACITY_RETRY_MS, countAttempt: false, payload };
      case "tide_closed":
      case "rejected":
        await context.record({ kind: GEN5_RELAY_REJECTED_KIND, origin: "system",
          summary: `Conflux が受け付けませんでした (${result.kind === "tide_closed" ? "潮流が閉じている" : "拒否"}、 潮流 ${route.target_tide}): ${result.message}` });
        return { kind: "failed", reason: result.kind, payload };
    }
  }

  /** Calliope の失敗: T9a の拒否は保留 (回数に数えない)、 形の不一致・生成の失敗は上限まで再試行。 */
  private async calliopeFailed(
    context: JobContext, progress: Progress, skill: Gen5CalliopeSkillName, result: Extract<Gen5CalliopeResult<Gen5CalliopeSkillName>, { ok: false }>,
  ): Promise<Step> {
    const payload = JSON.stringify(progress);
    if (result.kind === "refused") {
      await context.record({ kind: GEN5_TRIAGE_KIND, origin: "system", suffix: `held:${skill}`,
        summary: `Calliope (${skill}) の起動が断られたので保留します。 後で再試行します: ${result.reason}` });
      return { stop: { kind: "retry", reason: result.reason, delayMs: GEN5_REFUSED_RETRY_MS, countAttempt: false, payload } };
    }
    const failures = progress.failures + 1;
    if (failures < GEN5_CALLIOPE_MAX_ATTEMPTS) {
      return { stop: { kind: "retry", reason: result.reason, delayMs: CALLIOPE_RETRY_MS, countAttempt: false,
        payload: JSON.stringify({ ...progress, failures }) } };
    }
    await context.record({ kind: GEN5_TRIAGE_FAILED_KIND, origin: "system", suffix: skill,
      summary: `Calliope (${skill}) が ${failures} 回続けて失敗しました: ${result.reason}` });
    return { stop: { kind: "failed", reason: result.reason, payload } };
  }

  private transportFailed(progress: Progress, reason: string): Step {
    const failures = progress.failures + 1;
    const payload = JSON.stringify({ ...progress, failures });
    if (failures >= TRANSPORT_MAX_ATTEMPTS) return { stop: { kind: "failed", reason, payload } };
    return { stop: { kind: "retry", reason, delayMs: transportRetryDelay(failures), countAttempt: false, payload } };
  }
}

/** 1 回の実行の中で使い回す資料 (潮流と UX 基準は要るときに 1 度だけ読む) と記録の口。 */
class JobContext {
  private tidesRead: Promise<Gen5TideView[] | null> | null = null;
  private uxRead: Promise<Gen5UxSource[]> | null = null;

  constructor(
    private readonly deps: { conflux: Gen5ConfluxPort; uxSources: Gen5UxSourceReader; writer: Gen5EventWriter },
    readonly project: Gen5EnabledProject,
    readonly origin: Gen5ObservedEvent,
  ) {}

  proposalText(): string {
    return JSON.stringify({
      event_key: this.origin.event_key, project_code: this.project.code, summary: this.origin.summary,
      target_key: this.origin.target_key, ref_url: this.origin.ref_url, origin: this.origin.origin,
    }, null, 1);
  }

  tides(): Promise<Gen5TideView[] | null> {
    this.tidesRead ??= this.deps.conflux.tides(this.project.config.conflux_project).catch(() => null);
    return this.tidesRead;
  }

  async tidesText(): Promise<string> {
    const tides = await this.tides();
    if (tides === null) return "(Conflux の潮流一覧を読めませんでした。 既存の潮流を推測で作らず、 新しい潮流として扱ってよい)";
    return tides.length === 0 ? "(潮流はまだありません)" : JSON.stringify(tides, null, 1);
  }

  async uxText(): Promise<string> {
    this.uxRead ??= this.deps.uxSources.read(this.project);
    const sources = await this.uxRead;
    if (sources.length === 0) return "(このプロジェクトの UX 基準はありません。 根拠には「UX 基準なし」と書いてください)";
    return sources.map((source) => `### ${source.path}\n\n${source.text}`).join("\n\n");
  }

  async record(input: Omit<Gen5EventInput, "event_key" | "project_code" | "target_key"> & { suffix?: string; target_key?: string | null }): Promise<void> {
    const { suffix, target_key, ...rest } = input;
    await this.deps.writer.record({
      ...rest,
      event_key: gen5EventKey(input.kind, this.origin.event_key, suffix),
      project_code: this.project.code,
      target_key: target_key === undefined ? this.origin.target_key : target_key,
      summary: clip(input.summary),
    });
  }
}

function triageSummary(triage: Gen5PoTriage): string {
  return triage.action === "route"
    ? `潮流 ${triage.target_tide} (${triage.tide_title}) へ振り分け: ${triage.title} / UX: ${triage.ux_rationale}`
    : `見送り: ${triage.reason}`;
}

function readProgress(payload: string | null): Progress {
  if (!payload) return { ...EMPTY };
  try {
    const value = JSON.parse(payload) as Partial<Progress>;
    return { ...EMPTY, ...value, failures: typeof value.failures === "number" ? value.failures : 0 };
  } catch {
    return { ...EMPTY };
  }
}

/** 受付の記録 (`cc:gen5-proposal`) の summary。 */
export function gen5ProposalSummary(originSummary: string): string {
  return clip(`改善提案を受け付け、 振り分けに回しました: ${originSummary}`);
}
