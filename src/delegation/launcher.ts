import { launchArgumentEnv } from "../control/launch-brief/launch-argument.js";
import { spawnSession, type SpawnRequest } from "../control/spawner.js";
import {
  forgetPendingDelegationSpawnByRunId,
  recordPendingDelegationSpawn,
} from "../control/pending-delegation-spawns.js";
import {
  goalAndGoEnabled,
  resolveDelegationRuntimeEnv,
  type DelegationRuntimeOptions,
} from "../control/provider-preset.js";
import type { DelegationProvider, DelegationRunRow } from "../db/delegation-repo.js";
import { createChildLogger } from "../shared/logger.js";
import type { DelegationDefinition, InvokeInput } from "./contracts.js";

const log = createChildLogger("delegation/launcher");

export type DelegationSpawner = (
  req: SpawnRequest,
) => DelegationSpawnResult | Promise<DelegationSpawnResult>;

type DelegationSpawnResult = { ok: true; pid: number | null; command: string[] } | { ok: false; error: string };

export function resolveDelegationSpawner(override?: DelegationSpawner): DelegationSpawner {
  return override ?? spawnSession;
}

export interface ProcessLaunchResult {
  status: DelegationRunRow["status"];
  spawnPid: number | null;
  spawnCommand: string[] | null;
  error: string | null;
}

export async function launchDelegationProcess(input: {
  runId: string;
  definition: DelegationDefinition;
  invocation: InvokeInput;
  logicalProvider: DelegationProvider;
  spawnProvider: SpawnRequest["provider"];
  spawnArgs: string[];
  spawnEnv?: Record<string, string>;
  effectiveModel: string | null;
  effectiveOptions: DelegationRuntimeOptions;
  cwd?: string;
  branch: string | null;
  promptPath: string;
  startupInjectText: string;
  /**
   * 委託開始時刻 (UTC ISO 8601)。 子は `DELEGATION_STARTED_AT` として受け取り、
   * Augur の受け入れ集計 (`contracts report --since`) の起点に使う。 省略時は起動時刻。
   */
  startedAt?: string;
  spawner?: DelegationSpawner;
}): Promise<ProcessLaunchResult> {
  const spawner = resolveDelegationSpawner(input.spawner);
  const request: SpawnRequest = {
    provider: input.spawnProvider,
    // 起点を spawnSession まで運び、キューから後で起動する run も同じ判定を通す (未指定は other)。
    origin: input.invocation.origin ?? "other",
    mode: "window",
    cwd: input.cwd,
    args: input.spawnArgs.length > 0 ? input.spawnArgs : undefined,
    title: `delegation:${input.invocation.call_name}`,
    spawnId: input.runId,
    env: {
      ...(input.spawnEnv ?? {}),
      ...resolveDelegationRuntimeEnv(input.logicalProvider, input.effectiveOptions, input.effectiveModel),
      CONCORDIA_DELEGATION_PROMPT_FILE: input.promptPath,
      // claude は同じファイルを起動引数でも受け取る (spec/feature/launch-brief-delivery.md §1)。
      ...launchArgumentEnv(input.spawnProvider, input.promptPath),
      CONCORDIA_DELEGATION_RUN_ID: input.runId,
      // 契約書式の受け入れ条件を Augur で集計するときの `--since` 起点 (spec/feature/task-workflow.md §5)。
      DELEGATION_STARTED_AT: input.startedAt ?? new Date().toISOString(),
      ...(input.invocation.parent_session_id ? {
        CONCORDIA_DELEGATION_PARENT_SESSION_ID: input.invocation.parent_session_id,
        CONCORDIA_PARENT_SESSION_ID: input.invocation.parent_session_id,
      } : {}),
      CONCORDIA_DELEGATION_CALL_NAME: input.invocation.call_name,
    },
  };
  recordPendingDelegationSpawn({
    cwd: input.cwd,
    spawnId: input.runId,
    branch: input.branch,
    emoji: input.definition.emoji ?? null,
    callName: input.invocation.call_name,
    runId: input.runId,
    subsidiaryId: input.invocation.subsidiary_id ?? null,
    project: input.invocation.project ?? null,
    requesterDiscordUserId: input.invocation.requester_discord_user_id ?? null,
    budgetRequester: input.invocation.budget_requester ?? null,
    startupInjectText: input.startupInjectText,
    promptFilePath: input.promptPath,
    sourceDiscordGuildId: input.invocation.source_discord_guild_id ?? null,
    sourceDiscordChannelId: input.invocation.source_discord_channel_id ?? null,
    parentSessionId: input.invocation.parent_session_id ?? null,
    goalAndGo: goalAndGoEnabled(input.effectiveOptions),
    teamId: typeof input.effectiveOptions.team === "string" ? input.effectiveOptions.team : null,
    departmentId: input.invocation.department_id ?? null,
    memoriaTaskId: typeof input.invocation.memoria_task_id === "number"
      ? input.invocation.memoria_task_id
      : null,
    memoriaTaskTitle: typeof input.invocation.memoria_task_title === "string"
      ? input.invocation.memoria_task_title
      : null,
    launchOrigin: input.invocation.origin ?? "other",
  });
  const result = await spawner(request);
  if (result.ok) {
    log.info({
      run_id: input.runId,
      call_name: input.invocation.call_name,
      provider: input.logicalProvider,
      cwd: input.cwd,
      spawn_pid: result.pid,
      prompt_file: input.promptPath,
    }, "delegation spawn ok");
    return { status: "spawned", spawnPid: result.pid, spawnCommand: result.command, error: null };
  }
  forgetPendingDelegationSpawnByRunId(input.runId);
  log.warn({
    run_id: input.runId,
    call_name: input.invocation.call_name,
    provider: input.logicalProvider,
    cwd: input.cwd,
    error: result.error,
  }, "delegation spawn failed");
  return { status: "spawn_failed", spawnPid: null, spawnCommand: null, error: result.error };
}
