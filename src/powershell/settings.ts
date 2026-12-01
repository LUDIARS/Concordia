/**
 * PowerShell 実行の設定の読み取りと検証。
 *
 * 実行できる人を広げる値なので env だけで指定し、HTTP API からは書き換えられない。
 *
 * @implements CC-PSRUN-01
 * @implements CC-PSRUN-03
 */

export const POWERSHELL_DEFAULT_TIMEOUT_SEC = 60;
export const POWERSHELL_MAX_TIMEOUT_SEC = 600;

export interface PowerShellSettings {
  operatorIds: ReadonlySet<string>;
  /** 未指定なら null (呼び出し側が workspace root を使う)。 */
  cwd: string | null;
  timeoutMs: number;
}

export type PowerShellSettingsResult =
  | { ok: true; settings: PowerShellSettings }
  | { ok: false; reason: string };

export function readPowerShellOperatorIds(env: NodeJS.ProcessEnv): ReadonlySet<string> {
  return new Set(
    (env.CONCORDIA_POWERSHELL_OPERATOR_IDS ?? "").split(/[\s,;]+/).filter((id) => /^\d{5,32}$/.test(id)),
  );
}

export function readPowerShellSettings(env: NodeJS.ProcessEnv): PowerShellSettingsResult {
  const rawTimeout = env.CONCORDIA_POWERSHELL_TIMEOUT_SEC?.trim();
  const timeoutSec = rawTimeout ? Number(rawTimeout) : POWERSHELL_DEFAULT_TIMEOUT_SEC;
  if (!Number.isInteger(timeoutSec) || timeoutSec < 1 || timeoutSec > POWERSHELL_MAX_TIMEOUT_SEC) {
    return { ok: false, reason: `CONCORDIA_POWERSHELL_TIMEOUT_SEC は 1〜${POWERSHELL_MAX_TIMEOUT_SEC} の整数で指定してください。` };
  }
  return {
    ok: true,
    settings: {
      operatorIds: readPowerShellOperatorIds(env),
      cwd: env.CONCORDIA_POWERSHELL_CWD?.trim() || null,
      timeoutMs: timeoutSec * 1000,
    },
  };
}
