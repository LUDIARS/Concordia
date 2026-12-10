/**
 * PowerShell 実行の use case — 権限 → 検査 → 監査 → 実行 → 伏せ字の順を 1 か所で通す。
 * どの起動経路もここを通るので、経路ごとに関門が抜けることがない。
 *
 * @implements CC-PSRUN-01
 * @implements CC-PSRUN-03
 * @implements CC-PSRUN-06
 */

import type { PowerShellAudit, PowerShellAuditStart } from "../db/powershell-audit.js";
import { inspectPowerShellCommand } from "./command-policy.js";
import { redactPowerShellText } from "./output-redaction.js";
import type { PowerShellProcessInput } from "./process-runner.js";
import type { PowerShellSettingsResult } from "./settings.js";
import type { PowerShellExecution, PowerShellOutcome, PowerShellRequest, PowerShellRunnerPort } from "./types.js";

export const POWERSHELL_MAX_COMMAND_LENGTH = 6000;
export const POWERSHELL_MAX_OUTPUT_BYTES = 512 * 1024;

export interface PowerShellRunnerDeps {
  /** 社員名簿の `host_shell` 判定。 */
  hasHostShellRole: (userId: string) => boolean;
  settings: () => PowerShellSettingsResult;
  defaultCwd: () => string;
  isDirectory: (path: string) => Promise<boolean>;
  execute: (input: PowerShellProcessInput) => Promise<PowerShellExecution>;
  audit: PowerShellAudit;
  environment: () => NodeJS.ProcessEnv;
  knownSecrets: () => readonly string[];
  log: { info: (message: string) => void; warn: (message: string) => void };
}

export function createPowerShellRunner(deps: PowerShellRunnerDeps): PowerShellRunnerPort {
  let busy = false;

  /** 権限が無い理由。 実行できるなら null。 */
  function denialReason(input: Pick<PowerShellRequest, "actor" | "subsidiary">): string | null {
    if (input.actor.platform !== "discord" || input.subsidiary) {
      return "PowerShell の実行は本社の Discord からだけ使えます。";
    }
    if (!deps.hasHostShellRole(input.actor.userId)) {
      return "PowerShell を実行する権限がありません (社員名簿の執行役員が必要)。";
    }
    const settings = deps.settings();
    if (!settings.ok) return settings.reason;
    if (!settings.settings.operatorIds.has(input.actor.userId)) {
      return "PowerShell の実行者として指定されていません (CONCORDIA_POWERSHELL_OPERATOR_IDS)。";
    }
    return null;
  }

  async function run(request: PowerShellRequest): Promise<PowerShellOutcome> {
    const command = request.command.trim();
    const inspection = inspectPowerShellCommand(command);
    const knownSecrets = deps.knownSecrets();
    // 本文は検査を通ったものだけを、伏せ字をかけて残す。
    const storedText = inspection.allowed && command.length <= POWERSHELL_MAX_COMMAND_LENGTH
      ? redactPowerShellText(command, knownSecrets)
      : null;
    const base: Omit<PowerShellAuditStart, "verdict" | "status" | "workingDir"> = {
      actorPlatform: request.actor.platform,
      actorId: request.actor.userId,
      route: request.route,
      guildId: request.origin.guildId ?? null,
      channelId: request.origin.channelId ?? null,
      messageId: request.origin.messageId ?? null,
      commandText: storedText,
      commandLength: command.length,
      blockCategories: inspection.categories,
    };
    const refuse = async (verdict: "denied" | "blocked" | "rejected"): Promise<void> => {
      await deps.audit.record({ ...base, verdict, status: "not_run", workingDir: null });
      deps.log.warn(`powershell ${verdict} actor=${request.actor.userId} route=${request.route}`);
    };

    const denied = denialReason(request);
    if (denied) {
      await refuse("denied");
      return { kind: "denied", reason: denied };
    }
    if (!command || command.length > POWERSHELL_MAX_COMMAND_LENGTH) {
      await refuse("rejected");
      return { kind: "rejected", reason: `実行するテキストは 1〜${POWERSHELL_MAX_COMMAND_LENGTH} 文字にしてください。` };
    }
    if (!inspection.allowed) {
      await refuse("blocked");
      return { kind: "blocked", categories: inspection.categories };
    }
    const settings = deps.settings();
    if (!settings.ok) {
      await refuse("rejected");
      return { kind: "rejected", reason: settings.reason };
    }
    if (busy) {
      await refuse("rejected");
      return { kind: "rejected", reason: "別の PowerShell を実行中です。終わってからもう一度実行してください。" };
    }
    // 実行中の印は最初の await より前に立てる (同時の要求が両方通らないように)。
    busy = true;
    try {
      const cwd = settings.settings.cwd ?? deps.defaultCwd();
      if (!cwd || !(await deps.isDirectory(cwd))) {
        await refuse("rejected");
        return { kind: "rejected", reason: "作業フォルダが見つかりません (CONCORDIA_POWERSHELL_CWD を確認してください)。" };
      }
      // 実行前に記録する。 記録できなければここで例外になり、実行しない。
      const auditId = await deps.audit.record({ ...base, verdict: "allowed", status: "running", workingDir: cwd });
      deps.log.info(`powershell start audit=${auditId} actor=${request.actor.userId} route=${request.route}`);
      let execution: PowerShellExecution;
      try {
        execution = await deps.execute({
          command,
          cwd,
          timeoutMs: settings.settings.timeoutMs,
          maxOutputBytes: POWERSHELL_MAX_OUTPUT_BYTES,
          env: deps.environment(),
        });
      } catch (error) {
        await deps.audit.finish(auditId, { status: "error", exitCode: null, durationMs: null });
        const reason = redactPowerShellText((error as Error).message, knownSecrets);
        deps.log.warn(`powershell failed to start audit=${auditId}: ${reason}`);
        return { kind: "failed", reason };
      }
      await deps.audit.finish(auditId, {
        status: execution.timedOut ? "timed_out" : "completed",
        exitCode: execution.exitCode,
        durationMs: execution.durationMs,
      });
      return {
        kind: "completed",
        execution: {
          ...execution,
          stdout: redactPowerShellText(execution.stdout, knownSecrets),
          stderr: redactPowerShellText(execution.stderr, knownSecrets),
        },
      };
    } finally {
      busy = false;
    }
  }

  return { canRun: (input) => denialReason(input) === null, run };
}
