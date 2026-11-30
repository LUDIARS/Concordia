import { contract } from './ontime-runtime.js'; /* augur-inject:import:e9255f20 */
import augurContract_df355f5a from './session-git-hook-test-environment.contract.ts'; /* augur-inject:contract-predicate:14ff2490 */
/** @implements spec/feature/shared-startup-context.md — ローカル Vitest の環境分離 */

/** Prepare changes for the Vitest worker without mutating the supplied environment. */
export function sessionGitHookTestEnvironmentPatch(env: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const marker = env.CONCORDIA_SESSION_HOOK_CONFIG_INDEX;
  if (marker === undefined) return {};

  const countValue = env.GIT_CONFIG_COUNT ?? "";
  const count = Number(countValue);
  const index = Number(marker);
  if (!/^\d+$/.test(marker) || !/^\d+$/.test(countValue)
    || !Number.isSafeInteger(count) || !Number.isSafeInteger(index) || index >= count
    || env[`GIT_CONFIG_KEY_${index}`]?.toLowerCase() !== "core.hookspath") {
    throw new Error("Invalid Concordia session Git hook configuration index or count");
  }

  const patch: NodeJS.ProcessEnv = { GIT_CONFIG_COUNT: String(count - 1) };
  for (let slot = 0; slot < count; slot++) {
    const key = env[`GIT_CONFIG_KEY_${slot}`];
    const value = env[`GIT_CONFIG_VALUE_${slot}`];
    if (!key || value === undefined) throw new Error(`Missing Git configuration entry at index ${slot}`);
    if (slot > index) {
      patch[`GIT_CONFIG_KEY_${slot - 1}`] = key;
      patch[`GIT_CONFIG_VALUE_${slot - 1}`] = value;
    }
  }
  patch[`GIT_CONFIG_KEY_${count - 1}`] = undefined;
  patch[`GIT_CONFIG_VALUE_${count - 1}`] = undefined;
  for (const name of Object.keys(env)) {
    if (name.startsWith("CONCORDIA_SESSION_HOOK_")) patch[name] = undefined;
  }
  return patch;
}
// @ts-expect-error augur-inject
sessionGitHookTestEnvironmentPatch = contract(sessionGitHookTestEnvironmentPatch, { ...augurContract_df355f5a, contractId: 'vitest-session-git-hooks-C-633', mode: 'observe', sample: 1, where: 'src/control/session-git-hook-test-environment.ts:4', rule: 'contract-wrap', id: 'df355f5a' }); /* augur-inject:contract-wrap:df355f5a */
