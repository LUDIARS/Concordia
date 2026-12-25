/**
 * 管理操作の HTTP ハンドラの前に置く、 行為者の確認 (src/admin/admin-actor.ts の判定を HTTP へ写す)。
 *
 * - トークン未設定 (Cc 側): 403 `admin_token_not_configured`。 設定するまで誰も更新できない (fail-closed)。
 * - ヘッダーが無い: 401 `admin_token_required`。
 * - 一致しない: 403 `admin_token_mismatch`。
 */

import type { Context, MiddlewareHandler } from "hono";
import { ADMIN_TOKEN_HEADER, decideAdminActor, type AdminActorDecision } from "../admin/admin-actor.js";

export type AdminActorGuard = MiddlewareHandler;

const REJECTIONS = {
  not_configured: {
    status: 403,
    body: {
      error: "admin_token_not_configured",
      reason: "管理トークンが Cc に設定されていないため、 更新は受け付けません。 Cc の env CONCORDIA_ADMIN_TOKEN を設定してください。",
    },
  },
  missing: {
    status: 401,
    body: { error: "admin_token_required", reason: `ヘッダー ${ADMIN_TOKEN_HEADER} に管理トークンを付けてください。` },
  },
  mismatch: {
    status: 403,
    body: { error: "admin_token_mismatch", reason: "管理トークンが一致しません。" },
  },
} as const;

/** 要求の管理トークンを判定する。 */
export function adminActorOf(c: Context, configuredToken: string | null): AdminActorDecision {
  return decideAdminActor(c.req.header(ADMIN_TOKEN_HEADER)?.trim() || null, configuredToken);
}

/** 断った判定を応答にする。 */
export function rejectAdminActor(c: Context, decision: Extract<AdminActorDecision, { allowed: false }>): Response {
  const rejection = REJECTIONS[decision.reason];
  return c.json(rejection.body, rejection.status);
}

/** 管理トークンが一致した要求だけを次へ通す middleware を作る。 */
export function adminActorGuard(configuredToken: string | null): AdminActorGuard {
  return async (c, next) => {
    const decision = adminActorOf(c, configuredToken);
    if (decision.allowed) {
      await next();
      return;
    }
    return rejectAdminActor(c, decision);
  };
}
