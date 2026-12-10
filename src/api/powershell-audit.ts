/**
 * GET /v1/powershell/audit — PowerShell 実行の監査ログの読み取り。
 *
 * 読み取り専用。 コマンドを実行する HTTP の口は作らない (起動は Discord の人の操作だけ)。
 *
 * @implements CC-PSRUN-06
 */

import { Hono } from "hono";
import type { PowerShellAudit } from "../db/powershell-audit.js";

const DEFAULT_LIMIT = 50;
const MAX_LIMIT = 200;

export function powerShellAuditRouter(audit: Pick<PowerShellAudit, "list">): Hono {
  const app = new Hono();
  app.get("/audit", async (c) => {
    const raw = c.req.query("limit");
    const limit = raw === undefined ? DEFAULT_LIMIT : Number(raw);
    if (!Number.isInteger(limit) || limit < 1 || limit > MAX_LIMIT) {
      return c.json({ error: `limit must be an integer between 1 and ${MAX_LIMIT}` }, 400);
    }
    return c.json({ items: await audit.list(limit) });
  });
  return app;
}
