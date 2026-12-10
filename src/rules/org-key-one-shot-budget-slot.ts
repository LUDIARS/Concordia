/**
 * ワンショットの起動 (runClaude・runTextCodex) が使う、 組織キー予算の口の置き場 (adapter)。
 *
 * - 本体 (bootstrap/core.ts) は組織キー予算の組み立て (org-budget-runtime) の保存の口と、 しきい値の見回りを付けた口を入れる。
 * - 入れていないプロセス (chat-worker・workflow-worker などの worker) は、 そのプロセスの DB の口 (currentDbPort) の上に
 *   保存の口を作って使う。 予約・精算は同じ DB の書き込みのトランザクション (SQLite は `BEGIN IMMEDIATE`) で 1 本ずつになるので、
 *   本体と worker が並行しても上限を超えない。
 *   worker ではしきい値の知らせを送れない (送り先の Bot は本体にある) ので、 本体の 5 分ごとの見回りに任せる。
 *   依頼者を扱わないので HMAC の鍵は要らない (鍵の束は null)。
 * - DB が開けない (口を作れない) ときは null を返す。 起動側は呼ばない (fail-closed)。
 *
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT) §10.1
 */
import { currentDbPort } from "../db/index.js";
import { OrgKeyOneShotBudget, type OneShotBudget } from "../org-budget/org-key-one-shot-budget.js";
import { PortOrgBudgetStore } from "../org-budget/port-org-budget-store.js";
import { createChildLogger } from "../shared/logger.js";

const log = createChildLogger("org-key-one-shot");

let installed: OneShotBudget | null = null;
let fallback: { db: unknown; budget: OneShotBudget } | null = null;

/** このプロセスのワンショットが使う予算の口を入れる (null で外す)。 */
export function installOrgKeyOneShotBudget(budget: OneShotBudget | null): void {
  installed = budget;
}

/** ワンショットが使う予算の口。 作れなければ null (呼ばない)。 */
export function orgKeyOneShotBudget(): OneShotBudget | null {
  if (installed) return installed;
  try {
    // 開き直した DB (テスト・再起動) では作り直す。
    const db = currentDbPort();
    if (fallback?.db === db) return fallback.budget;
    const budget = new OrgKeyOneShotBudget({
      store: new PortOrgBudgetStore({ db, keyring: null }),
      log: { warn: (message) => log.warn(message) },
    });
    fallback = { db, budget };
    return budget;
  } catch (error) {
    log.warn({ err: (error as Error).message }, "org key one-shot budget is unavailable: one-shots are not run (fail-closed)");
    return null;
  }
}
