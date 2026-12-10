/**
 * 依頼窓口の組み立て (composition)。spawn と session 照合の adapter を結び、払い出し timer の寿命を持つ。
 * 部署「AI総合 / 雑用」は設定 desk.department_id、cwd は Castra root (実装メモ 3)。
 *
 * @implements spec/feature/request-desk.md — 結線
 */
import { dialectOf } from "../db/port/dialect.js";
import { randomUUID } from "node:crypto";
import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import { interactiveSpawnEnvironment } from "../control/interactive-spawn-env.js";
import { forgetPendingDelegationSpawnBySpawnId, recordPendingDelegationSpawn } from "../control/pending-delegation-spawns.js";
import { spawnSession } from "../control/spawner.js";
import { personalContractLaunchRefusal } from "../personal-contract/launch-origin.js";
import { createChildLogger } from "../shared/logger.js";
import { buildDeskStartupPrompt, type DeskRequest } from "./desk-request-policy.js";
import { DeskDispatcher, type DeskLaunchResult } from "./dispatcher.js";
import { DeskRepository } from "./repository.js";
import { DeskService } from "./service.js";
import { DeskRoutingDispatcher } from "./routing-dispatcher.js";
import { projectControlStartup } from "./project-control-prompt.js";
import { createDeskRoutingPorts, PROJECT_CONTROL_ROLE, type DeskRoutingRuntimeDeps } from "./routing-runtime.js";

/** 依頼窓口の依頼から起動するセッションの起点。依頼者は持ち主とは限らず、キューと再試行を挟む。 */
const DESK_LAUNCH_ORIGIN = "other" as const;

export const DESK_TICK_MS = 2_000;
const ENDED_STATUSES = new Set(["ended", "lost"]);

export interface DeskRuntimeDeps {
  db: DbQueryable;
  concordiaUrl: string;
  isEnabled: () => boolean;
  isCostBlocked: () => boolean;
  workspaceRoot: () => string;
  /** 空なら部署なし。存在しない部署は渡さない。 */
  departmentId: () => Promise<string | null>;
  writePrompt: (text: string) => Promise<string>;
  routing: DeskRoutingRuntimeDeps;
  /** 起動の差し替え (テスト用)。既定は spawnSession。 */
  spawn?: typeof spawnSession;
}

export interface DeskRuntime {
  service: DeskService;
  dispatcher: DeskDispatcher;
  /** 依頼の状態が変わったときの受け手 (Discord のスレッド)。null で外す。 */
  attachListener: (listener: ((request: DeskRequest) => void) | null) => void;
  stop: () => Promise<void>;
}

export function createDeskRuntime(deps: DeskRuntimeDeps): DeskRuntime {
  const log = createChildLogger("desk");
  const repo = new DeskRepository(deps.db);
  const routingPorts = createDeskRoutingPorts(deps.routing, repo, deps.concordiaUrl);
  const service = new DeskService(repo, {
    now: Date.now, id: randomUUID, isEnabled: deps.isEnabled, projects: deps.routing.projects,
    canClaim: async (id, project) => (await routingPorts.projectControl(project))?.id === id,
    delegationRun: routingPorts.delegationRun,
    requestForChildSession: routingPorts.requestForChildSession,
  });
  const spawn = deps.spawn ?? spawnSession;
  let listener: ((request: DeskRequest) => void) | null = null;
  const findSessionBySpawnId = async (spawnId: string): Promise<string | null> => (await queryOne<{ id: string }>(deps.db,
    `SELECT id FROM sessions WHERE ${dialectOf(deps.db).jsonText("metadata", "$.concordia_spawn_id")} = ? LIMIT 1`, [spawnId]))?.id ?? null;
  const logError = (error: unknown) => log.error({ err: error }, "desk dispatch failed");

  const launch = async (request: DeskRequest, spawnId: string): Promise<DeskLaunchResult> => {
    // 依頼窓口からの起動は他人起点 (origin=other)。個人契約の AI では起動しない (spec/feature/personal-contract-auto-stop.md)。
    const refusal = personalContractLaunchRefusal(DESK_LAUNCH_ORIGIN);
    if (refusal) return { ok: false, error: refusal };
    const cwd = deps.workspaceRoot();
    if (!cwd) return { ok: false, error: "Castra root (workspace root) が設定されていません" };
    const prompt = buildDeskStartupPrompt(request, deps.concordiaUrl);
    const promptFile = await deps.writePrompt(prompt);
    recordPendingDelegationSpawn({
      cwd, spawnId, callName: "desk", departmentId: await deps.departmentId(), startupInjectText: prompt,
    });
    const result = await spawn({
      provider: request.provider, origin: DESK_LAUNCH_ORIGIN, cwd, cwdProvided: true, spawnId,
      title: `依頼 ${request.id.slice(0, 8)}`, env: interactiveSpawnEnvironment(request.provider, promptFile),
    });
    if (!result.ok) {
      forgetPendingDelegationSpawnBySpawnId(spawnId);
      return { ok: false, error: result.error };
    }
    return { ok: true };
  };

  const dispatcher = new DeskDispatcher(repo, {
    now: Date.now,
    id: randomUUID,
    isEnabled: deps.isEnabled,
    isCostBlocked: deps.isCostBlocked,
    launch,
    findSessionBySpawnId,
    isSessionEnded: async (sessionId) => {
      const row = await queryOne<{ status: string }>(deps.db, "SELECT status FROM sessions WHERE id = ?", [sessionId]);
      return row ? ENDED_STATUSES.has(row.status) : null;
    },
    onChange: (request) => listener?.(request),
    logError,
  });
  const routing = new DeskRoutingDispatcher(repo, {
    ...routingPorts,
    now: Date.now, id: randomUUID, isCostBlocked: deps.isCostBlocked, findSessionBySpawnId, logError,
    onChange: (request) => listener?.(request),
    async launch(request, project, spawnId) {
      const refusal = personalContractLaunchRefusal(DESK_LAUNCH_ORIGIN);
      if (refusal) return { ok: false, error: refusal };
      const cwd = project.repoPath;
      const prompt = projectControlStartup(project.code);
      const promptFile = await deps.writePrompt(prompt);
      recordPendingDelegationSpawn({ cwd, spawnId, callName: PROJECT_CONTROL_ROLE, project: project.code,
        departmentId: await deps.departmentId(), startupInjectText: prompt, goalAndGo: false });
      const result = await spawn({ provider: request.provider, origin: DESK_LAUNCH_ORIGIN, cwd, cwdProvided: true, spawnId,
        title: `${project.code} プロジェクト管制`, env: interactiveSpawnEnvironment(request.provider, promptFile) });
      if (!result.ok) forgetPendingDelegationSpawnBySpawnId(spawnId);
      return result.ok ? { ok: true } : { ok: false, error: result.error };
    },
  });

  let nextRetirementCheck = 0;
  // dispatcher と routing は、 前の回が走っている間は次の tick を飛ばす。
  const timer = setInterval(() => {
    try {
      dispatcher.tick();
      routing.tick();
      const now = Date.now();
      if (now >= nextRetirementCheck) {
        nextRetirementCheck = now + 60_000;
        void routingPorts.retireSuperseded().catch((error) => log.error({ err: error }, "desk retirement check failed"));
      }
    } catch (error) { log.error({ err: error }, "desk tick failed"); }
  }, DESK_TICK_MS);
  timer.unref();

  return {
    service,
    dispatcher,
    attachListener: (next) => { listener = next; },
    stop: async () => {
      clearInterval(timer);
      await Promise.all([dispatcher.stop(), routing.stop()]);
    },
  };
}
