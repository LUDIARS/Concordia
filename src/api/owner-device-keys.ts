/**
 * /v1/owner-device-keys — 本人のウィジェット書き込み用 端末の鍵の管理 API。
 *
 * - loopback・管理トークン (`x-concordia-admin-token` / adminActorGuard) 必須。
 * - 全応答に Cache-Control: no-store を付与する。
 * - GET  /v1/owner-device-keys           一覧 (id, name, issued_at, revoked_at, last_used_at のみ。ハッシュも平文も返さない)
 * - POST /v1/owner-device-keys           発行 ({ name } → 鍵の平文を 1 回だけ返す)
 * - POST /v1/owner-device-keys/:id/revoke 失効
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { Hono } from "hono";
import type { AdminActorGuard } from "./admin-actor-guard.js";
import {
  InvalidOwnerDeviceKeyInputError,
  OWNER_DEVICE_KEY_UNAVAILABLE_ERROR,
  OwnerDeviceKeyNotFoundError,
  OwnerDeviceKeyUnavailableError,
} from "../owner-widget-entry/device-key-domain.js";
import type { OwnerDeviceKeysService } from "../owner-widget-entry/device-key-service.js";

export interface OwnerDeviceKeysApiDeps {
  deviceKeys: Pick<OwnerDeviceKeysService, "list" | "issue" | "revoke">;
  authorize: AdminActorGuard;
}

function isPlainObject(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null && !Array.isArray(value);
}

export function ownerDeviceKeysRouter(deps: OwnerDeviceKeysApiDeps): Hono {
  const app = new Hono();
  app.use("*", async (c, next) => {
    c.header("cache-control", "no-store");
    await next();
  });

  app.get("/", deps.authorize, async (c) => {
    try {
      const keys = await deps.deviceKeys.list();
      return c.json({ keys });
    } catch (err) {
      if (err instanceof OwnerDeviceKeyUnavailableError) {
        return c.json({ error: OWNER_DEVICE_KEY_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: OWNER_DEVICE_KEY_UNAVAILABLE_ERROR }, 503);
    }
  });

  app.post("/", deps.authorize, async (c) => {
    const body = await c.req.json().catch(() => null);
    if (!isPlainObject(body)) {
      return c.json({ error: "invalid_owner_device_key_input", message: "request body must be a JSON object" }, 400);
    }
    try {
      const issued = await deps.deviceKeys.issue(body.name);
      return c.json(
        {
          key: issued.key,
          device_key: issued.plaintext,
        },
        201,
      );
    } catch (err) {
      if (err instanceof InvalidOwnerDeviceKeyInputError) {
        return c.json({ error: err.code, message: err.message }, 400);
      }
      if (err instanceof OwnerDeviceKeyUnavailableError) {
        return c.json({ error: OWNER_DEVICE_KEY_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: OWNER_DEVICE_KEY_UNAVAILABLE_ERROR }, 503);
    }
  });

  app.post("/:id/revoke", deps.authorize, async (c) => {
    const id = c.req.param("id");
    try {
      const key = await deps.deviceKeys.revoke(id);
      return c.json({ key });
    } catch (err) {
      if (err instanceof OwnerDeviceKeyNotFoundError) {
        return c.json({ error: err.code }, 404);
      }
      if (err instanceof OwnerDeviceKeyUnavailableError) {
        return c.json({ error: OWNER_DEVICE_KEY_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: OWNER_DEVICE_KEY_UNAVAILABLE_ERROR }, 503);
    }
  });

  return app;
}
