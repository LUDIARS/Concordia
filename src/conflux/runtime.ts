import type { DbPort, DbQueryable } from "../db/port/types.js";
import type { StaffRepo } from "../db/staff-repo.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { RevisorClient } from "../pr/revisor-client.js";
import { isConfluxLocalPeer } from "../api/conflux.js";
import type { InstructionService } from "../agent-instructions/instruction-service.js";
import { createChildLogger } from "../shared/logger.js";
import { runConfluxBuild } from "./build-runner.js";
import { readConfluxConfig } from "./config.js";
import { confluxIdentity } from "./identity.js";
import { confluxProject, createConfluxLaunch } from "./launch.js";
import { createMergeObserver } from "./merge-observer.js";
import { projectMergeReturn, type MergeReturnProgressLookups } from "./merge-return-progress.js";
import { MergeReturnRepository, type MergeReturnRecord } from "./merge-return-repository.js";
import { MergeReturnService } from "./merge-return-service.js";
import { ConfluxRepository } from "./repository.js";
import { ConfluxRequests } from "./requests.js";
import type { SpawnInput } from "./models.js";
import type { SpawnLaunchOutcome } from "./spawn-ledger.js";
import { startConfluxWorker } from "./worker.js";

type LaunchDeps = Parameters<typeof createConfluxLaunch>[0];

export async function createConfluxRuntime(deps: Omit<LaunchDeps, "destinations"> & {
  db: DbPort;
  env: NodeJS.ProcessEnv;
  staff: StaffRepo;
  revisor: Pick<RevisorClient, "getLocalPrDetail" | "listMergedLocalPrFactsSince">;
  projects: Pick<ProjectCodesRepo, "findByCode" | "findByRepoOrigin" | "list">;
  breaker: (tx: DbQueryable) => Promise<{ status: "OPEN" | "CLOSED"; reason: string | null }>;
  instructions: Pick<InstructionService, "registerInTransaction" | "get">;
  publicHost?: string;
  /** 再試遊の受付台帳に記録が入った (Gen5 の送り手、 spec/feature/gen5-flow-driver.md)。 */
  onMergeReturnRecorded?: (record: MergeReturnRecord) => void;
  /** Conflux の起動の結果を Cc の変更列に積む (CC-CF-INV-05)。 */
  onSpawnLaunched?: (input: SpawnInput, outcome: SpawnLaunchOutcome) => Promise<void> | void;
}) {
  const log = createChildLogger("conflux-integration");
  const config = readConfluxConfig(deps.env);
  const repo = new ConfluxRepository(deps.db);
  const launch = createConfluxLaunch({ ...deps, destinations: config.destinations });
  const requestService = new ConfluxRequests(repo, {
    ...launch,
    onLaunched: deps.onSpawnLaunched,
    canBuild: (code) => Object.hasOwn(config.builds, code) && confluxProject(deps.projects, code) !== null,
  });
  const mergeReturnRepo = new MergeReturnRepository(deps.db);
  const mergeReturns = new MergeReturnService({
    settings: (code) => {
      if (!Object.hasOwn(config.mergeReturns, code)) return undefined;
      const { platforms, agent = "muse", build = true } = config.mergeReturns[code];
      return { platforms, agent, build };
    },
    breaker: deps.breaker,
    requests: requestService,
    instructions: deps.instructions,
    onRecorded: deps.onMergeReturnRecorded,
  });
  const pullRequest = (id: string) => deps.revisor.getLocalPrDetail(id);
  const mergeObserver = createMergeObserver({
    enabledAt: await mergeReturnRepo.syncEnabledProjects(Object.keys(config.mergeReturns), Date.now()),
    repository: mergeReturnRepo,
    service: mergeReturns,
    projects: deps.projects,
    pullRequest,
    listMerges: (since) => deps.revisor.listMergedLocalPrFactsSince(since),
    report: (message) => log.info(message),
  });
  const worker = startConfluxWorker(repo, {
    runBuild: async (job, signal) => {
      const project = confluxProject(deps.projects, job.project_code);
      if (!project || !Object.hasOwn(config.builds, project.code)) throw new Error("Conflux build runner unavailable");
      await runConfluxBuild(project.repo_path, config.builds[project.code], job, signal);
    },
    integrations: config.integrations,
    pullRequest,
    onMerged: async (_binding, pr) => mergeObserver.observe(pr),
    discoverMerges: mergeObserver.discover,
    hook: config.hook,
    warn: (message) => log.warn(message),
  });
  return {
    routes: {
      requests: requestService,
      publicHost: deps.publicHost,
      isLocalPeer: isConfluxLocalPeer,
      identity: (token: string) => confluxIdentity(token, config.actors, deps.staff,
        async (id) => id === "hq" || (await deps.subsidiaries.find(id))?.enabled === 1),
    },
    hookEvidence: async () => ({ configured: config.hook !== null, ...await repo.hookEvidence() }),
    /** Read-only control view: intake + build + linked instruction (+ relay when given). */
    recentMergeReturns: async (relay?: MergeReturnProgressLookups["relay"]) => {
      const views = [];
      for (const record of await mergeReturnRepo.recent()) {
        views.push(await projectMergeReturn(record, {
          buildStatus: async (key) => repo.buildStatus(key),
          instruction: async (id) => deps.instructions.get(id),
          relay,
        }));
      }
      return views;
    },
    stop: worker.stop,
  };
}
