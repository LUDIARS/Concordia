/**
 * 確認フロー API。 Discord コマンド `/confirm` はここを HTTP で叩く。
 *
 * start/ok/ng は人の操作で、 だれが行ったかは内部トークン (Discord の Bot) か管理トークンで決める
 * (src/release/confirm-approval-policy.ts)。
 *
 * サービスの起動・停止を伴うので、 start/ok/ng は **testing claim** を必ず通す
 * (他セッションが同じサービスを触っていたら双方に警告 inject が飛ぶ)。
 *
 * spec/feature/develop-confirm-flow.md §6。
 */

import { Hono } from "hono";
import { z } from "zod";
import type { ConfirmService } from "../release/confirm-service.js";
import type { TestingClaimsRepo } from "../db/testing-claims-repo.js";
import { openTestingClaim, releaseTestingClaims } from "../testing/claim-lifecycle.js";
import { resolveConfirmOperator } from "../release/confirm-approval-policy.js";
import { INTERNAL_ACTOR_TOKEN_HEADER, internalActorVerified } from "../shared/internal-actor-token.js";
import { adminActorOf, rejectAdminActor } from "./admin-actor-guard.js";

const ActionSchema = z.object({
  service: z.string().min(1).max(64),
  /** 操作した人の名乗り。 Bot の要求 (`discord:<ID>`) のときだけ人として扱い、 ほかは testing claim の表示に使う。 */
  session_id: z.string().max(120).optional(),
  reason: z.string().max(500).optional(),
});

export interface ConfirmApiDeps {
  service: ConfirmService;
  testingClaims?: TestingClaimsRepo;
  /** 管理トークン。 未設定なら、 Bot の要求のほかは断る。 */
  adminActorToken: string | null;
  /** 内部トークン。 未設定なら Bot の名乗りを受けない。 */
  internalActorToken: string | null;
}

export function confirmRouter(deps: ConfirmApiDeps): Hono {
  const app = new Hono();

  app.get("/", async (c) => c.json({ confirms: await deps.service.list() }));

  app.post("/:action{start|ok|ng}", async (c) => {
    const action = c.req.param("action") as "start" | "ok" | "ng";
    const body = await c.req.json().catch(() => null);
    const parsed = ActionSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    const { service, session_id, reason } = parsed.data;
    const operator = resolveConfirmOperator({
      claimed: session_id ?? null,
      internalVerified: internalActorVerified(c.req.header(INTERNAL_ACTOR_TOKEN_HEADER), deps.internalActorToken),
      adminToken: adminActorOf(c, deps.adminActorToken),
    });
    if (!operator.allowed) return rejectAdminActor(c, operator);
    // 起動・停止を伴うので作業宣言する。 claim は advisory なので衝突しても止めない
    // (Concordia が両者に警告を流す)。
    const claimant = session_id ?? `confirm:${service}`;
    const now = Math.floor(Date.now() / 1000);
    if (deps.testingClaims) {
      await openTestingClaim(deps.testingClaims, {
        service,
        sessionId: claimant,
        note: `confirm ${action}`,
        now,
      });
    }
    try {
      const result =
        action === "start" ? await deps.service.start(service, operator.principal)
        : action === "ok" ? await deps.service.ok(service, operator.principal)
        : await deps.service.ng(service, reason);
      return c.json(result, result.ok ? 200 : 409);
    } finally {
      if (deps.testingClaims) {
        await releaseTestingClaims(deps.testingClaims, {
          sessionId: claimant,
          service,
          now: Math.floor(Date.now() / 1000),
        });
      }
    }
  });

  return app;
}
