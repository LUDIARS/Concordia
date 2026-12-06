/**
 * PowerShell 実行の本番の組み立て (社員名簿・監査 DB・env 設定・プロセス起動)。
 *
 * @implements CC-PSRUN-01
 */

import { stat } from "node:fs/promises";
import type Database from "better-sqlite3";
import { createPowerShellAudit } from "../db/powershell-audit.js";
import type { StaffRepo } from "../db/staff-repo.js";
import { authorizeStaffCapability } from "../staff/capability-authorization.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import { collectSecretEnvValues } from "./output-redaction.js";
import { runPowerShellProcess } from "./process-runner.js";
import { createPowerShellRunner } from "./run-command.js";
import { readPowerShellSettings } from "./settings.js";
import type { PowerShellRunnerPort } from "./types.js";

export function createPowerShellRuntime(input: {
  db: Database.Database;
  staff: Pick<StaffRepo, "roleOf">;
  /** 持ち主の判定器。 host_shell は持ち主だけ (さらに実行者の指定も要る)。 */
  inputAuthority: InputAuthorityResolver;
  /** 作業フォルダ未指定時に使う workspace root (live 解決)。 */
  workspaceRoot: () => string;
  log: { info: (message: string) => void; warn: (message: string) => void };
}): PowerShellRunnerPort {
  return createPowerShellRunner({
    hasHostShellRole: (userId) => authorizeStaffCapability(input.staff, input.inputAuthority, "discord", userId, "host_shell").allowed,
    settings: () => readPowerShellSettings(process.env),
    defaultCwd: input.workspaceRoot,
    isDirectory: async (path) => {
      try {
        return (await stat(path)).isDirectory();
      } catch {
        return false; // 読めないフォルダは「無い」と同じく実行しない。
      }
    },
    execute: runPowerShellProcess,
    audit: createPowerShellAudit(input.db),
    environment: () => process.env,
    knownSecrets: () => collectSecretEnvValues(process.env),
    log: input.log,
  });
}
