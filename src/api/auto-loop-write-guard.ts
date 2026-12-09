/**
 * オートループの設定 (`/v1/admin/auto-loop`) の書き込みに、 管理トークンを求める
 * (spec/feature/org-key-budget.md §2・持ち主の判断 D9)。 読み出しは今のまま通す。
 *
 * 旧の予算の口 (`/v1/personal-budget`・`/v1/usage-budgets`) にも同じ確認を付けていたが、 B10 で口そのものを外した。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §2・§12 (D9)
 */
import type { Hono, MiddlewareHandler } from "hono";
import type { AdminActorGuard } from "./admin-actor-guard.js";

export const AUTO_LOOP_WRITE_PREFIX = "/v1/admin/auto-loop";
const WRITE_METHODS = new Set(["POST", "PUT", "PATCH", "DELETE"]);

/** 書き込みの要求で、 管理トークンを求めるものか (純関数)。 */
export function autoLoopWriteNeedsAdmin(method: string, path: string): boolean {
  if (!WRITE_METHODS.has(method.toUpperCase())) return false;
  return path === AUTO_LOOP_WRITE_PREFIX || path.startsWith(`${AUTO_LOOP_WRITE_PREFIX}/`);
}

/** オートループの口のルートより前に置く。 */
export function requireAdminForAutoLoopWrites(app: Hono, guard: AdminActorGuard): void {
  const middleware: MiddlewareHandler = async (c, next) => {
    if (!autoLoopWriteNeedsAdmin(c.req.method, c.req.path)) {
      await next();
      return;
    }
    return guard(c, next);
  };
  app.use(AUTO_LOOP_WRITE_PREFIX, middleware);
  app.use(`${AUTO_LOOP_WRITE_PREFIX}/*`, middleware);
}
