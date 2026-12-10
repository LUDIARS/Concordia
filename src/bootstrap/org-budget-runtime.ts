/**
 * 組織キー予算の組み立て (composition)。 保存の口 (OrgBudgetStore)・管理の口 (OrgBudgetAdmin)・相談 API の予算の口
 * (ConsultBudget)・しきい値の見回り・定期の仕事を、 同じ鍵の束と DB で作る。
 *
 * - 鍵: env の値は起動の先頭で 1 回だけ取り出して env から消す (core.ts の takeOrgBudgetKeyEnv。 子プロセスを起こす前)。
 *   取り出した値をここへ渡す。 env をもう一度読むと消えた env を読んで鍵が無いことになるので、 ここでは env を読まない。
 *   env に値が無ければ Cc のデータ用フォルダ (DB と同じフォルダ) の下の `org-budget-keys/` の鍵ファイルを読む。
 *   まだ鍵を使ったことが無ければ作る (org-budget-keys.ts)。 鍵は DB に入れない。
 * - 読んだ鍵の版を DB (org_budget_hmac_keys) に足す (syncKeyVersions)。
 * - 鍵が無い・読めない (fail-closed で依頼者を受けない) ときは、 ログと `error.reported` (持ち主への通知) で知らせる。
 *   起動後に鍵ファイルが消えたときも、 夜の見回りで知らせる (次の起動から受けなくなるため)。
 * - 定期の仕事: 期限を過ぎた予約を 5 分ごとに見積もり額で台帳へ移す。 夜 (日本時間 3 時以降に 1 日 1 回) に集計を
 *   台帳と予約から作り直して照合する。 しきい値の見回りは 5 分ごとと、 相談 API の精算の後。
 * - 相談 API (B4)・Cc 自身のワンショット (B5) は、 ここで作った `store` と `keyring` を使う。
 * - DB は非同期の口 (spec/design/db-port.md) 越しに触る。 鍵の版の登録を待つので、 組み立ては Promise を返す。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2 の 5・§6.3・§6.4・§7.1・§10.2
 */
import { access } from "node:fs/promises";
import { dirname } from "node:path";
import { ConsultBudget } from "../consultation/api/consult-api-budget.js";
import { OrgBudgetSessionsRepo } from "../db/org-budget-sessions-repo.js";
import type { DbPort } from "../db/port/types.js";
import { orgBudgetKeyFilePath, type KeyProtector } from "../org-budget/budget-key-file.js";
import { budgetMonthRange, budgetPeriodKeys } from "../org-budget/budget-period.js";
import { HEAD_OFFICE_COMPANY_ID } from "../org-budget/budget-tier.js";
import type { OrgBudgetAdmin } from "../org-budget/org-budget-admin.js";
import {
  REQUESTER_HMAC_KEY_FILE,
  resolveRequesterKeyring,
  resolveVendorUserIdKey,
  VENDOR_USER_ID_KEY_FILE,
  type OrgBudgetKeyEnv,
  type RequesterKeySource,
} from "../org-budget/org-budget-keys.js";
import type { RequesterHmacKeyring } from "../org-budget/requester-hmac.js";
import { HEAD_OFFICE_NAME, PortOrgBudgetAdmin, type OrgBudgetCompany } from "../org-budget/port-org-budget-admin.js";
import { PortOrgBudgetStore } from "../org-budget/port-org-budget-store.js";
import { PortOrgBudgetThresholdNotifier, type OrgBudgetOwnerNotice } from "../org-budget/port-org-budget-threshold-notifier.js";
import { startSupervisedInterval } from "../shared/loop-bulkhead.js";
import type { ConsultLimitMarkStore } from "../kvs/consult-limit-marks.js";

export const ORG_BUDGET_ERROR_SOURCE = "org-budget";
export const ORG_BUDGET_EXPIRE_INTERVAL_MS = 5 * 60_000;
export const ORG_BUDGET_RECONCILE_CHECK_MS = 30 * 60_000;
/** しきい値の見回りの間隔。 */
export const ORG_BUDGET_NOTICE_INTERVAL_MS = 5 * 60_000;
/** 夜の照合を始める日本時間の時刻。 */
export const ORG_BUDGET_RECONCILE_HOUR_JST = 3;
const HOUR_MS = 3_600_000;
const DAY_MS = 24 * HOUR_MS;

export const REQUESTER_KEY_FILE_DELETED_NOTICE =
  "組織キー予算: 依頼者の照合の鍵ファイルが消えています。いまは手元の鍵で動いていますが、次の起動から相談の依頼者を受け付けなくなります (fail-closed)。"
  + "鍵ファイルを戻してください。";

/** 夜の照合をいま行うか (純関数)。 日本時間の 3 時以降で、 その日にまだ行っていなければ true。 */
export function nightlyReconcileDue(nowMs: number, lastDayKey: string | null): boolean {
  const jstHour = Math.floor(((nowMs + 9 * HOUR_MS) % DAY_MS) / HOUR_MS);
  return jstHour >= ORG_BUDGET_RECONCILE_HOUR_JST && budgetPeriodKeys(nowMs).day !== lastDayKey;
}

/** 照合で見る範囲の始まり (前の月の最後の日を含めて、 今月の頭から)。 */
export function reconcileSinceMs(nowMs: number): number {
  return budgetMonthRange(nowMs).startMs - DAY_MS;
}

async function fileExists(path: string): Promise<boolean> {
  try {
    await access(path);
    return true;
  } catch {
    return false;
  }
}

export interface OrgBudgetRuntimeDeps {
  db: DbPort;
  dbPath: string;
  /** 起動の先頭で env から取り出した鍵の値 (takeOrgBudgetKeyEnv)。 */
  keyEnv: OrgBudgetKeyEnv;
  subsidiaries: () => Promise<readonly OrgBudgetCompany[]>;
  /** しきい値の知らせ (本社の Bot が DM で送る)。 */
  notifyOwner: (notice: OrgBudgetOwnerNotice) => void;
  log: { info(message: string): void; warn(message: string): void; error(message: string): void };
  /** 鍵の異常の持ち主への通知 (reportError)。 */
  report(source: string, message: string): void;
  nowMs?: () => number;
  /** 鍵ファイルを包む口 (既定は Windows で DPAPI。 テストで差し替える)。 */
  protector?: KeyProtector;
  /** 定期の仕事を動かすか (テストでは止める)。 */
  startJobs?: boolean;
  /** 人の日・月の上限に達した依頼者の KVS の印 (F5a。 KVS を使うときだけ)。 管理の書き込みのたびに世代を上げる。 */
  limitMarks?: ConsultLimitMarkStore | null;
}

/** 印の世代を上げる管理の書き込み (上限・人の行・ひも付け・停止スイッチ・鍵の版)。 */
const LIMIT_CHANGING_ADMIN_METHODS = [
  "putOrg", "putCompany", "putSelf", "putPersonLimits", "addLink", "removeLink", "splitLink", "merge", "putStop", "setHmacKeyState",
] as const satisfies ReadonlyArray<keyof OrgBudgetAdmin>;

/**
 * 管理の口を包み、 上限に関わる書き込みの後に KVS の印の世代を上げる (前の判定で置いた印で断り続けないように)。
 * 印が無ければそのまま返す。
 */
export function adminResettingLimitMarks(admin: OrgBudgetAdmin, marks: ConsultLimitMarkStore | null | undefined): OrgBudgetAdmin {
  if (!marks) return admin;
  const wrapped: Record<string, unknown> = {};
  for (const name of LIMIT_CHANGING_ADMIN_METHODS) {
    const original = admin[name] as (input: never) => Promise<unknown>;
    wrapped[name] = async (input: never) => {
      try {
        return await original.call(admin, input);
      } finally {
        await marks.reset();
      }
    };
  }
  return new Proxy(admin, {
    get(target, property, receiver) {
      if (typeof property === "string" && Object.hasOwn(wrapped, property)) return wrapped[property];
      const value: unknown = Reflect.get(target, property, receiver);
      return typeof value === "function" ? (value as (...args: unknown[]) => unknown).bind(target) : value;
    },
  });
}

export interface OrgBudgetRuntime {
  keyring: RequesterHmacKeyring | null;
  store: PortOrgBudgetStore;
  admin: OrgBudgetAdmin;
  /** 相談 API の起動前の判定とターンの予算の口。 */
  budget: ConsultBudget;
  requesterKeySource: RequesterKeySource;
  /** 精算の後や定期の処理から呼ぶ、 しきい値の見回り。 */
  checkThresholds: () => Promise<number>;
  /** 夜の照合と鍵ファイルの見回り (定期の仕事から呼ぶ。 テストからも呼べる)。 */
  nightly(): Promise<void>;
  stop(): void;
}

export async function createOrgBudgetRuntime(deps: OrgBudgetRuntimeDeps): Promise<OrgBudgetRuntime> {
  const nowMs = deps.nowMs ?? Date.now;
  const dataDir = dirname(deps.dbPath);
  const requesterKeyFile = orgBudgetKeyFilePath(dataDir, REQUESTER_HMAC_KEY_FILE);
  const keyLog = { warn: (message: string) => deps.log.warn(message) };
  const protector = deps.protector ? { protector: deps.protector } : {};
  const notify = (message: string) => {
    deps.log.error(message);
    deps.report(ORG_BUDGET_ERROR_SOURCE, message);
  };

  const keyVersionsKnown = await new PortOrgBudgetStore({ db: deps.db, keyring: null }).hasKeyVersions();
  const requester = resolveRequesterKeyring({ envRaw: deps.keyEnv.requesterKeys, keyVersionsKnown, keyFile: requesterKeyFile, log: keyLog, ...protector });
  const vendor = resolveVendorUserIdKey({
    envRaw: deps.keyEnv.vendorUserIdKey, keyFile: orgBudgetKeyFilePath(dataDir, VENDOR_USER_ID_KEY_FILE), log: keyLog, ...protector,
  });
  const keyring = requester.keyring;
  const store = new PortOrgBudgetStore({ db: deps.db, keyring });
  const added = await store.syncKeyVersions(nowMs());
  deps.log.info(`org budget keys ready requester=${requester.source} vendor_user_id=${vendor.source} added_versions=${added.length}`);
  if (requester.notice) notify(requester.notice);
  if (!vendor.key) deps.log.warn(`org budget vendor user id key is unavailable (${vendor.source}); pseudonymous ids are not sent`);

  const admin = adminResettingLimitMarks(new PortOrgBudgetAdmin({ db: deps.db, keyring: () => keyring, subsidiaries: deps.subsidiaries }), deps.limitMarks);
  const companyName = async (companyId: string): Promise<string> => {
    if (companyId === HEAD_OFFICE_COMPANY_ID) return HEAD_OFFICE_NAME;
    return (await deps.subsidiaries()).find((company) => company.id === companyId)?.name ?? companyId;
  };
  const notifier = new PortOrgBudgetThresholdNotifier({ db: deps.db, companyName, send: deps.notifyOwner });
  const checkThresholds = (): Promise<number> => notifier.check(nowMs());
  const checkThresholdsQuietly = (): void => {
    checkThresholds().catch((error) => deps.log.warn(`org budget threshold check failed: ${(error as Error).message}`));
  };

  const budget = new ConsultBudget({
    store,
    sessions: new OrgBudgetSessionsRepo(deps.db),
    vendorUserIds: vendor.key,
    log: { warn: (message) => deps.log.warn(message) },
    nowMs,
    onSettled: checkThresholdsQuietly,
    limitMarks: deps.limitMarks ?? null,
  });

  let lastReconcileDay: string | null = null;
  const nightly = async (): Promise<void> => {
    const now = nowMs();
    if (!nightlyReconcileDue(now, lastReconcileDay)) return;
    lastReconcileDay = budgetPeriodKeys(now).day;
    if ((requester.source === "file" || requester.source === "created") && !(await fileExists(requesterKeyFile))) {
      notify(REQUESTER_KEY_FILE_DELETED_NOTICE);
    }
    const result = await store.reconcileUsage({ nowMs: now, sinceMs: reconcileSinceMs(now) });
    if (result.corrected.length > 0) deps.log.warn(`org budget reconcile corrected cells=${result.corrected.length} checked=${result.checked}`);
    else deps.log.info(`org budget reconcile checked=${result.checked}`);
  };

  const jobs = deps.startJobs === false ? [] : [
    startSupervisedInterval("org-budget-expire", async () => {
      const { expired } = await store.expireReservations(nowMs());
      if (expired > 0) deps.log.warn(`org budget expired reservations=${expired} (settled at the estimate)`);
    }, { intervalMs: ORG_BUDGET_EXPIRE_INTERVAL_MS, initialDelayMs: 60_000, log: keyLog }),
    startSupervisedInterval("org-budget-reconcile", nightly, { intervalMs: ORG_BUDGET_RECONCILE_CHECK_MS, initialDelayMs: 5 * 60_000, log: keyLog }),
    startSupervisedInterval("org-budget-thresholds", async () => { await checkThresholds(); }, {
      intervalMs: ORG_BUDGET_NOTICE_INTERVAL_MS, initialDelayMs: ORG_BUDGET_NOTICE_INTERVAL_MS, log: keyLog,
    }),
  ];

  return {
    keyring,
    store,
    admin,
    budget,
    requesterKeySource: requester.source,
    checkThresholds,
    nightly,
    stop: () => { for (const job of jobs) job.stop(); },
  };
}
