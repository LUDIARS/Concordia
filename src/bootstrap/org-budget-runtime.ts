/**
 * 組織キー予算の組み立て (composition)。 管制の HMAC の鍵を env から 1 回だけ取り出し (取り出したら env から消す)、
 * 保存の口 (OrgBudgetStore)・管理の口 (OrgBudgetAdmin)・しきい値の見回りを同じ鍵の束と DB で作る。
 *
 * 鍵を env から取り出すのはここだけにする (2 か所で取り出すと、 後の方は消えた env を読んで鍵が無いことになる)。
 * 相談 API (B4)・Cc 自身のワンショット (B5) は、 ここで作った `store` と `keyring` を使う。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.4・§7.1・§10.2
 */
import type Database from "better-sqlite3";
import { HEAD_OFFICE_COMPANY_ID } from "../org-budget/budget-tier.js";
import type { OrgBudgetAdmin } from "../org-budget/org-budget-admin.js";
import type { OrgBudgetStore } from "../org-budget/org-budget-store.js";
import { takeRequesterHmacKeyringFromEnv, type RequesterHmacKeyring } from "../org-budget/requester-hmac.js";
import { HEAD_OFFICE_NAME, SqliteOrgBudgetAdmin, type OrgBudgetCompany } from "../org-budget/sqlite-org-budget-admin.js";
import { SqliteOrgBudgetStore } from "../org-budget/sqlite-org-budget-store.js";
import { SqliteOrgBudgetThresholdNotifier, type OrgBudgetOwnerNotice } from "../org-budget/sqlite-org-budget-threshold-notifier.js";

/** しきい値の見回りの間隔。 */
export const ORG_BUDGET_NOTICE_INTERVAL_MS = 5 * 60_000;

export interface OrgBudgetRuntimeDeps {
  db: Database.Database;
  /** 鍵を取り出して消す env (起動時の process.env)。 */
  env: Record<string, string | undefined>;
  subsidiaries: () => readonly OrgBudgetCompany[];
  /** 持ち主への知らせ (本社の Bot が DM で送る)。 */
  notifyOwner: (notice: OrgBudgetOwnerNotice) => void;
  log: { info(message: string): void; warn(message: string): void; error(message: string): void };
  nowMs?: () => number;
}

export interface OrgBudgetRuntime {
  keyring: RequesterHmacKeyring | null;
  store: OrgBudgetStore;
  admin: OrgBudgetAdmin;
  /** 精算の後や定期の処理から呼ぶ、 しきい値の見回り。 */
  checkThresholds: () => Promise<number>;
  stop: () => void;
}

function takeKeyring(deps: OrgBudgetRuntimeDeps): RequesterHmacKeyring | null {
  try {
    return takeRequesterHmacKeyringFromEnv(deps.env);
  } catch (error) {
    // 壊れた鍵では依頼者を受けない (fail-closed)。 起動は止めない (Cc の他の機能は動かす)。 文に鍵の値は入らない。
    deps.log.error(`org budget hmac keys rejected: ${(error as Error).message}`);
    return null;
  }
}

export function createOrgBudgetRuntime(deps: OrgBudgetRuntimeDeps): OrgBudgetRuntime {
  const nowMs = deps.nowMs ?? (() => Date.now());
  const keyring = takeKeyring(deps);
  const store = new SqliteOrgBudgetStore({ db: deps.db, keyring });
  const added = store.syncKeyVersions(nowMs());
  if (added.length > 0) deps.log.info(`org budget hmac key versions registered: ${added.join(",")}`);
  if (!keyring) deps.log.warn("org budget hmac keys are not set: requesters are not accepted on the org key (fail-closed)");
  const admin = new SqliteOrgBudgetAdmin({ db: deps.db, keyring: () => keyring, subsidiaries: deps.subsidiaries });
  const companyName = (companyId: string): string => {
    if (companyId === HEAD_OFFICE_COMPANY_ID) return HEAD_OFFICE_NAME;
    return deps.subsidiaries().find((company) => company.id === companyId)?.name ?? companyId;
  };
  const notifier = new SqliteOrgBudgetThresholdNotifier({ db: deps.db, companyName, send: deps.notifyOwner });
  const checkThresholds = (): Promise<number> => notifier.check(nowMs());
  const timer = setInterval(() => {
    checkThresholds().catch((error) => deps.log.warn(`org budget threshold check failed: ${(error as Error).message}`));
  }, ORG_BUDGET_NOTICE_INTERVAL_MS);
  timer.unref?.();
  return { keyring, store, admin, checkThresholds, stop: () => clearInterval(timer) };
}

