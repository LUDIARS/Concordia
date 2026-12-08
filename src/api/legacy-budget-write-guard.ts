/**
 * 旧の予算の口 (`/v1/personal-budget`・`/v1/usage-budgets`) とオートループの設定 (`/v1/admin/auto-loop`) の書き込みに、
 * 管理トークンを求める (spec/feature/org-key-budget.md §2・持ち主の判断 D9、 タスク B6)。 読み出しは今のまま通す。
 * 旧の仕組みそのものを外すのは B10。
 *
 * 例外: `/v1/usage-budgets/suspensions/:id/resume` は Discord の「再開」ボタンの口で、 既に内部の行為者トークン
 * (Discord の gateway が認証した人を入口が渡す) を求めている。 ここで管理トークンも求めるとボタンが使えなくなるので、 対象から外す。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §2・§12 (D9)
 */
import type { Hono, MiddlewareHandler } from "hono";
import type { AdminActorGuard } from "./admin-actor-guard.js";

export const LEGACY_BUDGET_WRITE_PREFIXES = ["/v1/personal-budget", "/v1/usage-budgets", "/v1/admin/auto-loop"] as const;
const WRITE_METHODS = new Set(["POST", "PUT", "PATCH", "DELETE"]);
const EXEMPT = /^\/v1\/usage-budgets\/suspensions\/[^/]+\/resume\/?$/;

/** 書き込みの要求で、 管理トークンを求めるものか (純関数)。 */
export function legacyBudgetWriteNeedsAdmin(method: string, path: string): boolean {
  if (!WRITE_METHODS.has(method.toUpperCase())) return false;
  if (EXEMPT.test(path)) return false;
  return LEGACY_BUDGET_WRITE_PREFIXES.some((prefix) => path === prefix || path.startsWith(`${prefix}/`));
}

/** 旧の口のルートより前に置く。 */
export function requireAdminForLegacyBudgetWrites(app: Hono, guard: AdminActorGuard): void {
  const middleware: MiddlewareHandler = async (c, next) => {
    if (!legacyBudgetWriteNeedsAdmin(c.req.method, c.req.path)) {
      await next();
      return;
    }
    return guard(c, next);
  };
  for (const prefix of LEGACY_BUDGET_WRITE_PREFIXES) {
    app.use(prefix, middleware);
    app.use(`${prefix}/*`, middleware);
  }
}
