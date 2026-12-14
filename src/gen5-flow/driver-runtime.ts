/**
 * Gen5 の送り手の組み立て (spec/feature/gen5-flow-driver.md)。 bootstrap が呼ぶ。
 *
 * CONCORDIA_GEN5_PROJECTS が空なら何も購読せず、 ジョブも回さない (他のプロジェクトに影響しない)。
 * ジョブの走らせ手の timer と、 変更列・受付台帳の購読はここが所有し、 stop で外して走っている処理を待つ。
 */
import type { OneShotTier } from "@ludiars/one-shot";
import type { DbQueryable } from "../db/port/types.js";
import type { PraeformaSpecPort } from "../glab-unity-hub/application/ports.js";
import type { ManagementEvent } from "../management/domain.js";
import { ManagementRepository } from "../management/repository.js";
import type { InternalEventInput } from "../management/service.js";
import type { ClaudeRunResult } from "../rules/claude-runner.js";
import type { SeparateAccountKeyPresence } from "../rules/separate-account-text-model.js";
import type { ActioBinding } from "../taskflow/actio-binding.js";
import type { ActioBindingScope } from "../taskflow/actio-binding-scope.js";
import type { ActioTransport } from "../taskflow/actio-transport.js";
import { Gen5AdoptionJob } from "./application/adoption-job.js";
import { Gen5ImplementJob } from "./application/implement-job.js";
import { SessionGen5ImplementLauncher } from "./adapters/implement-launcher.js";
import { Gen5CalliopeRunner } from "./application/calliope-runner.js";
import { Gen5Driver, type Gen5MergeReturnFact, type Gen5SubmittedReview } from "./application/driver.js";
import { Gen5JobRunner } from "./application/job-runner.js";
import { Gen5ProposalJob } from "./application/proposal-job.js";
import { Gen5ReplayJob } from "./application/replay-job.js";
import { Gen5StageTracker } from "./application/stage-tracker.js";
import { ActioGen5TaskWriter } from "./adapters/actio-task-writer.js";
import { gen5OneShotWriter, gen5SeparateAccountReady, readGen5CalliopeSkill } from "./adapters/calliope-one-shot.js";
import { gen5PersonalOneShotWriter } from "./adapters/calliope-personal-one-shot.js";
import { HttpGen5Conflux, type Gen5ConfluxTarget } from "./adapters/conflux-client.js";
import { gen5CalliopePersonalProduct, gen5ImplementPersonalProduct, type Gen5Mode } from "./domain/mode.js";
import { SqlGen5JobStore } from "./adapters/job-store.js";
import { ManagementEventWriter, ManagementStageLedger, toGen5ObservedEvent } from "./adapters/management-ledger.js";
import { PraeformaGen5SpecSync } from "./adapters/praeforma-spec-sync.js";
import { RegisteredGen5Projects, type RegisteredProjects } from "./adapters/project-directory.js";
import { ProcessGen5ReplayLauncher } from "./adapters/replay-launcher.js";
import { FileGen5UxSources } from "./adapters/ux-sources.js";
import type { Gen5ProjectsConfig } from "./domain/project-config.js";

export interface Gen5DriverRuntime {
  /** 有効なプロジェクトが 1 つも無ければ false (購読もジョブも無い)。 */
  enabled: boolean;
  onMergeReturnRecorded: (record: Gen5MergeReturnFact) => void;
  onReviewSubmitted: (pullRequest: Gen5SubmittedReview) => void;
  onInject: (source: string | null, text: string, ts: number) => void;
  start: () => Promise<void>;
  stop: () => Promise<void>;
}

const DISABLED: Gen5DriverRuntime = {
  enabled: false,
  onMergeReturnRecorded: () => {},
  onReviewSubmitted: () => {},
  onInject: () => {},
  start: async () => {},
  stop: async () => {},
};

export function createGen5DriverRuntime(input: {
  config: Gen5ProjectsConfig;
  db: DbQueryable;
  management: {
    recordInternalEvent(event: InternalEventInput): Promise<boolean>;
    onEventRecorded(listener: (event: ManagementEvent) => void): () => void;
  };
  projects: RegisteredProjects;
  /** Conflux の場所とトークン (readConfluxConfig の hook)。 無ければ起動時に投げる (中継できないのに黙って回さない)。 */
  /** 運用モード (domain/mode.ts)。 */
  mode: Gen5Mode;
  /** Conflux の宛先 (gen5ConfluxTarget)。 Gen5 が有効なときだけ呼ぶ (組織モードで宛先が無ければ投げるため)。 */
  conflux: (mode: Gen5Mode) => Gen5ConfluxTarget;
  praeforma: Pick<PraeformaSpecPort, "createFragment" | "requestReconstruction">;
  actioTransport: Pick<ActioTransport, "request">;
  actioBindings: (scope?: ActioBindingScope) => Promise<readonly ActioBinding[]>;
  runText: (prompt: string, options: { tier?: OneShotTier; timeoutMs?: number }) => Promise<ClaudeRunResult>;
  separateAccountKeys: () => SeparateAccountKeyPresence;
  /** Actio のタスクを実装させるセッションの指示を書き出す (起動時に渡すファイル)。 */
  writePrompt: (prompt: string) => Promise<string>;
  /** いまセッションを起こせるか (費用の停止中は false)。 */
  canLaunchSession: () => boolean;
  /** 個人契約の claude CLI の起動先 (T9a の個人プロダクト gen5-calliope の実行に使う)。 */
  claudeLaunch: () => Promise<{ file: string; prefixArgs: readonly string[] }>;
  warn: (message: string, detail?: Record<string, unknown>) => void;
  now?: () => number;
}): Gen5DriverRuntime {
  if (Object.keys(input.config).length === 0) return DISABLED;
  const now = input.now ?? Date.now;
  const ledger = new ManagementStageLedger(new ManagementRepository(input.db));
  const writer = new ManagementEventWriter(input.management);
  const projects = new RegisteredGen5Projects(input.projects, input.config);
  const store = new SqlGen5JobStore(input.db);
  const conflux = new HttpGen5Conflux(input.conflux(input.mode));

  const proposal = new Gen5ProposalJob({
    ledger, writer, conflux,
    calliope: new Gen5CalliopeRunner({
      personalProduct: gen5CalliopePersonalProduct(input.mode),
      separateAccountReady: () => gen5SeparateAccountReady(input.separateAccountKeys),
      skillBody: (name) => readGen5CalliopeSkill(name),
      write: gen5OneShotWriter(input.runText),
      writePersonal: gen5PersonalOneShotWriter({ launch: input.claudeLaunch }),
    }),
    uxSources: new FileGen5UxSources(),
    specs: new PraeformaGen5SpecSync(input.praeforma),
  });
  const implement = new Gen5ImplementJob({
    ledger, writer,
    launcher: new SessionGen5ImplementLauncher({ writePrompt: input.writePrompt, canLaunch: input.canLaunchSession }),
    personalProduct: gen5ImplementPersonalProduct(input.mode),
  });
  const adoption = new Gen5AdoptionJob({ ledger, writer, actio: new ActioGen5TaskWriter(input.actioTransport, input.actioBindings) });
  const replay = new Gen5ReplayJob({ writer, launcher: new ProcessGen5ReplayLauncher() });
  const runner = new Gen5JobRunner({
    store, projects, now, warn: input.warn,
    handlers: {
      proposal: (job, project) => proposal.run(job, project),
      adoption: (job, project) => adoption.run(job, project),
      implement: (job, project) => implement.run(job, project),
      replay: (job, project, signal) => replay.run(job, project, signal),
    },
  });
  const driver = new Gen5Driver({
    projects, writer, now, warn: input.warn,
    tracker: new Gen5StageTracker({ ledger, writer }),
    jobs: store,
    wake: () => runner.tick(),
  });

  let unsubscribe: (() => void) | null = null;
  return {
    enabled: true,
    onMergeReturnRecorded: (record) => driver.onMergeReturn(record),
    onReviewSubmitted: (pullRequest) => driver.onReviewSubmitted(pullRequest),
    onInject: (source, text, ts) => driver.onInject(source, text, ts),
    start: async () => {
      unsubscribe = input.management.onEventRecorded((event) => driver.onEvent(toGen5ObservedEvent(event)));
      await runner.start();
    },
    stop: async () => {
      unsubscribe?.();
      unsubscribe = null;
      await runner.stop();
      await driver.idle();
    },
  };
}
