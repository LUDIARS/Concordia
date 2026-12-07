/**
 * /v1/spawn — orchestrator endpoint. Spawns a new lictor-wrapped Claude
 * Code / Codex session in Windows Terminal or as a direct macOS process.
 *
 * Auth: Bearer token from `<cwd>/.spawn.token` (`Authorization: Bearer ...`
 * or `X-Concordia-Token: ...`). `GET /v1/spawn/info` (no auth) returns the
 * absolute path of the token file so callers can locate it without knowing
 * Concordia's cwd in advance.
 *
 * Concurrency is bounded by the platform launcher.
 */

import { Hono } from "hono";
import { randomUUID } from "node:crypto";
import {
  isSpawnProvider,
  isInteractiveSpawnPlatformSupported,
  resolveAgentHomeCwd,
  resolveCastraDefaultCwd,
  spawnSession,
  SPAWN_PROVIDERS,
  type SpawnMode,
  type SpawnRequest,
} from "../control/spawner.js";
import {
  ensureSpawnToken,
  extractBearer,
  spawnTokenPath,
  tokenMatches,
} from "../control/token.js";
import { createChildLogger } from "../shared/logger.js";
import { prepareSpawnTarget } from "../control/spawn-target.js";
import {
  forgetPendingDelegationSpawnBySpawnId,
  recordPendingDelegationSpawn,
} from "../control/pending-delegation-spawns.js";
import type { TeamsRepo } from "../db/teams-repo.js";
import { SESSION_CAP_ERROR_PREFIX, type CompanySessionCapDecision } from "../cost/company-session-cap.js";

import { launchRefusalResponse, requestLaunchOrigin } from "./launch-origin-request.js";
import { personalContractLaunchRefusal } from "../personal-contract/launch-origin.js";

const log = createChildLogger("api/spawn");

export interface SpawnApiDeps {
  /** cwd Concordia was started in — used for token storage. */
  cwd?: string;
  /**
   * 管理トークン (T5)。spawn token はワークスペースのファイルにあり AI セッションも読めるので、
   * 持ち主の操作とみなすのは管理トークンが一致したときだけ (spec/feature/personal-contract-auto-stop.md)。
   */
  adminActorToken?: string | null;
  /**
   * Workspace-root resolver used only by the central forbidden-root guard and
   * legacy info response. Omitting body.cwd no longer launches in this path;
   * the caller must select an individual project cwd.
   */
  resolveDefaultCwd?: () => string;
  /**
   * 日次トークン予算を超過している間 true を返す。 true の間は spawn を 429 で
   * 拒否する (Concordia 発の新規セッション起動を止める)。 未指定なら無効。
   */
  isCostBlocked?: () => boolean;
  /**
   * 本社の同時セッション上限 (spec/feature/usage-budgets.md §9)。 この token 経路は本社の
   * セッションだけを起動するので本社の枠を見る。 上限以上なら 429。 未注入なら判定しない。
   */
  checkSessionCap?: () => CompanySessionCapDecision;
  teams?: TeamsRepo;
}

export function spawnRouter(deps: SpawnApiDeps = {}): Hono {
  const app = new Hono();
  const cwd = deps.cwd ?? process.cwd();
  const expectedToken = ensureSpawnToken(cwd);

  log.info({ tokenPath: spawnTokenPath(cwd) }, "spawn endpoint enabled");

  // No-auth: where to find the token + the default cwd UI will pre-fill.
  // (We don't return the token VALUE — only the path so callers can find it.)
  app.get("/info", (c) => {
    return c.json({
      token_path: spawnTokenPath(cwd),
      platform_supported: isInteractiveSpawnPlatformSupported(),
      default_cwd: resolveCastraDefaultCwd(deps.resolveDefaultCwd?.()),
    });
  });

  app.use("*", async (c, next) => {
    // /info is the only no-auth route; it's matched above before this hits.
    const provided = extractBearer((name) => c.req.header(name) ?? undefined);
    if (!provided || !tokenMatches(expectedToken, provided)) {
      return c.json({ error: "missing or invalid token" }, 401, {
        "www-authenticate": 'Bearer realm="concordia-spawn"',
      });
    }
    await next();
  });

  app.post("/", async (c) => {
    // 日次トークン予算を超過している間は新規セッション起動を拒否する。
    if (deps.isCostBlocked?.()) {
      return c.json(
        { error: "cost budget exceeded — daily token budget reached, spawn blocked" },
        429,
      );
    }
    const cap = deps.checkSessionCap?.();
    if (cap && !cap.allowed) return c.json({ error: `${SESSION_CAP_ERROR_PREFIX}${cap.reason}` }, 429);
    let body: Record<string, unknown>;
    try {
      body = await c.req.json<Record<string, unknown>>();
    } catch {
      return c.json({ error: "invalid JSON" }, 400);
    }
    const provider = (body.provider as string) ?? "claude";
    if (!isSpawnProvider(provider)) {
      return c.json(
        { error: `unknown provider: ${provider} (valid: ${SPAWN_PROVIDERS.join(", ")})` },
        400,
      );
    }
    const requestedTeamValue = typeof body.team === "string" ? body.team.trim() : "";
    const requestedTeam = requestedTeamValue ? deps.teams?.findByIdOrSlug(requestedTeamValue) ?? null : null;
    if (requestedTeamValue && !deps.teams) {
      return c.json({ error: "team registry unavailable" }, 503);
    }
    if (requestedTeamValue && !requestedTeam) {
      return c.json({ error: `unknown team: ${requestedTeamValue}` }, 400);
    }
    // This token-authenticated endpoint creates head-office sessions. Subsidiary
    // sessions enter through the scoped admin/delegation path carrying subsidiary_id.
    if (requestedTeam?.subsidiary_id) {
      return c.json({ error: "team_not_owned_by_head_office" }, 400);
    }
    // 起点: 管理トークンが一致したときだけ self。行為者の自己申告は受けない。それ以外は self-automation で、
    // 個人契約では起動しない (spec/feature/personal-contract-auto-stop.md)。
    const launchOrigin = requestLaunchOrigin(c, body, { adminActorToken: deps.adminActorToken ?? null }, { acceptActor: false });
    const launchRefusal = personalContractLaunchRefusal(launchOrigin.origin);
    if (launchRefusal) return launchRefusalResponse(c, launchOrigin, launchRefusal);
    const mode: SpawnMode = body.mode === "window" ? "window" : "tab";
    const target = await prepareSpawnTarget({
      cwd: await resolveAgentHomeCwd(provider, body.cwd, deps.resolveDefaultCwd?.()),
      branch: body.branch,
      worktree: body.worktree,
    });
    if (!target.ok) return c.json({ error: target.error }, 400);
    const request: SpawnRequest = {
      provider,
      origin: launchOrigin.origin,
      mode,
      args: Array.isArray(body.args)
        ? (body.args as unknown[]).filter((x): x is string => typeof x === "string")
        : undefined,
      cwd: target.cwd,
      cwdProvided: typeof body.cwd === "string" && body.cwd.trim().length > 0,
      title: typeof body.title === "string" ? body.title : undefined,
      env: requestedTeam ? { CONCORDIA_TEAM_ID: requestedTeam.id } : undefined,
      // env は外部入力からは受け取らない (CWE-78 RCE 対策)。 spawn child に渡る env は
      // Concordia 内部が設定する allowlist key のみ (spawner.sanitizeSpawnEnv)。
    };

    const id = randomUUID();
    recordPendingDelegationSpawn({
      cwd: target.cwd,
      spawnId: id,
      branch: target.branch,
      callName: "spawn-api",
      teamId: requestedTeam?.id ?? null,
    });
    request.spawnId = id;
    const result = await spawnSession(request);
    if (!result.ok) {
      forgetPendingDelegationSpawnBySpawnId(id);
      return c.json({ error: result.error }, 400);
    }
    log.info({ id, provider, mode, pid: result.pid }, "spawn launched");
    return c.json({ ok: true, id, pid: result.pid, command: result.command });
  });

  return app;
}
