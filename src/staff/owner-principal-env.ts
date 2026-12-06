/**
 * 持ち主の識別の env adapter。
 *
 * 持ち主と許した相手は env だけで指定する (`CONCORDIA_POWERSHELL_OPERATOR_IDS` と同じ扱い)。
 * 設定画面・HTTP API・AI セッションからは変えられない。 反映は再起動。
 * 未設定なら誰も持ち主にならない (fail-closed) — 配備の前に env を入れないと、
 * 持ち主自身も操作できなくなる (spec/setup/owner-principal.md)。
 */

import { hasAnyOwner, parseOwnerPrincipal, type OwnerPrincipal } from "./owner-principal.js";

export const OWNER_PRINCIPAL_ENV = {
  ownerDiscordIds: "CONCORDIA_OWNER_DISCORD_IDS",
  ownerSlackIds: "CONCORDIA_OWNER_SLACK_IDS",
  trustedDiscordIds: "CONCORDIA_TRUSTED_INPUT_DISCORD_IDS",
  trustedSlackIds: "CONCORDIA_TRUSTED_INPUT_SLACK_IDS",
} as const;

export function readOwnerPrincipal(env: NodeJS.ProcessEnv): OwnerPrincipal {
  return parseOwnerPrincipal({
    ownerDiscordIds: env.CONCORDIA_OWNER_DISCORD_IDS,
    ownerSlackIds: env.CONCORDIA_OWNER_SLACK_IDS,
    trustedDiscordIds: env.CONCORDIA_TRUSTED_INPUT_DISCORD_IDS,
    trustedSlackIds: env.CONCORDIA_TRUSTED_INPUT_SLACK_IDS,
  });
}

/** 起動時に読み、 持ち主が居ない・形式違いの ID があることをログで知らせる。 */
export function loadOwnerPrincipal(
  env: NodeJS.ProcessEnv,
  log: { warn: (message: string) => void },
): OwnerPrincipal {
  const principal = readOwnerPrincipal(env);
  for (const rejected of principal.rejected) {
    log.warn(`owner principal: ${OWNER_PRINCIPAL_ENV[rejected.field]} has an invalid user id; ignored`);
  }
  if (!hasAnyOwner(principal)) {
    log.warn(
      `owner principal: ${OWNER_PRINCIPAL_ENV.ownerDiscordIds} / ${OWNER_PRINCIPAL_ENV.ownerSlackIds} are unset; ` +
        "no one can spawn, control, merge, approve or answer (fail-closed)",
    );
  }
  return principal;
}
