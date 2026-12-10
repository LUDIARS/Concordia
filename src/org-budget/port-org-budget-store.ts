/**
 * 組織キー予算の保存の口 (OrgBudgetStore) の実装 (adapter)。 非同期の DB の口 (spec/design/db-port.md) の上で読み書きする。
 *
 * - 予約・精算・期限切れ・照合・依頼者の同定は、 口の書き込みのトランザクション (`mode: "write"`) 1 つで行う。
 *   SQLite では `BEGIN IMMEDIATE` で書き込みのロックを先に取るので、 本体と worker (別のプロセス・接続) が同じ DB を開いても、
 *   「合計を読む → 判定 → 予約を書く」の間はほかの書き手が待ち、 並行しても上限を超えない (§6.3、 F5a)。
 *   Postgres では、 同じトランザクションの頭で関わる段の鍵を決まった順番でロックする (port-budget-locks.ts、
 *   spec/feature/org-key-budget.md §6.3 の「Postgres での排他」)。 段が行を読まないと分からない精算・期限切れは、
 *   読む → ロック → 読み直す。
 * - トランザクションの中では DB と同期の計算 (判定の純関数・HMAC) だけを行い、 ほかのものを待たない (db-port.md §3)。
 * - 判定は純関数 (budget-limits・budget-admission・budget-settlement) が行い、 ここは行の読み書きと順番だけを持つ。
 * - 集計 (org_budget_usage) は予約・精算・期限切れと同じトランザクションで更新し、 夜の照合で台帳と予約から作り直す。
 * - 依頼者は鍵の束 (RequesterHmacKeyring) で HMAC にしてから扱う。 照合すべき版の鍵が無ければ受けない (fail-closed)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1〜§6.4・§10.1・§10.2
 */
import { randomUUID } from "node:crypto";
import { orgKeyPrice, priceTableVersion } from "../cost/price-table.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { OrgBudgetHmacKeysRepo } from "../db/org-budget-hmac-keys-repo.js";
import { cellSourceOf, OrgBudgetLedgerRepo, type OrgBudgetReservationRow } from "../db/org-budget-ledger-repo.js";
import { OrgBudgetPeopleRepo } from "../db/org-budget-people-repo.js";
import { OrgBudgetRefusalsRepo } from "../db/org-budget-refusals-repo.js";
import { OrgBudgetUsageRepo, type UsageCellTotals } from "../db/org-budget-usage-repo.js";
import type { DbPort, DbQueryable, DbTransaction } from "../db/port/types.js";
import { lockBudgetTiers, RECONCILE_LOCK_KEY } from "./port-budget-locks.js";
import { ZERO_AMOUNT, type BudgetAmount } from "./budget-amount.js";
import { decideReservation, newRequesterAllowed, type TierUsage } from "./budget-admission.js";
import { ORG_BUDGET_DEFAULTS } from "./budget-defaults.js";
import { maxNewRequestersPerDay, maxSessionsPerPerson, newcomerPersonConfig, resolveSubjectLimits, type LimitResolution } from "./budget-limits.js";
import { budgetPeriodKeys, type BudgetPeriodKeys } from "./budget-period.js";
import { actualCallCostMicroUsd, settleExpiredReservation, settleReservation } from "./budget-settlement.js";
import { budgetTierKey, ORG_BUDGET_VENDORS, subjectCompanyId, subjectTiers, type BudgetSubject, type OrgBudgetVendor } from "./budget-tier.js";
import { usageCellId, usageCells, type UsageCell } from "./budget-usage-cells.js";
import type {
  ExpireResult, LaunchLimits, OrgBudgetStore, ReconcileResult, RefusalInput, RequesterResolution, ReserveInput, ReserveResult, SettleInput, SettleResult, UsageSnapshot,
} from "./org-budget-store.js";
import { planKeyVersions, type RequesterHmacKeyring, type RequesterPlatform } from "./requester-hmac.js";

export interface PortOrgBudgetStoreDeps {
  db: DbPort;
  /** 管制の鍵の束。 無ければ依頼者を受けない (Cc 自身の枠は使える)。 */
  keyring: RequesterHmacKeyring | null;
  /** 行の ID を作る (テストで決定的にするため注入できる)。 */
  newId?: () => string;
}

/** 1 つのトランザクション (または口) の上の repo の組。 */
interface BudgetRepos {
  config: OrgBudgetConfigRepo;
  keys: OrgBudgetHmacKeysRepo;
  people: OrgBudgetPeopleRepo;
  usage: OrgBudgetUsageRepo;
  ledger: OrgBudgetLedgerRepo;
  refusals: OrgBudgetRefusalsRepo;
}

function reposOn(db: DbQueryable): BudgetRepos {
  return {
    config: new OrgBudgetConfigRepo(db),
    keys: new OrgBudgetHmacKeysRepo(db),
    people: new OrgBudgetPeopleRepo(db),
    usage: new OrgBudgetUsageRepo(db),
    ledger: new OrgBudgetLedgerRepo(db),
    refusals: new OrgBudgetRefusalsRepo(db),
  };
}

/** 予約の行の 3 つの段 (組織・会社・主体)。 */
function reservationTiers(reservation: OrgBudgetReservationRow): string[] {
  return [reservation.org_tier, reservation.company_tier, reservation.subject_tier];
}

function isVendor(value: string): value is OrgBudgetVendor {
  return (ORG_BUDGET_VENDORS as readonly string[]).includes(value);
}

function assertLaunchSubject(input: ReserveInput): void {
  // 人の段を使うのは相談 API の依頼者だけ。 Cc 自身のワンショットに依頼者の依頼を代行させない (CC-OKB-INV-11)。
  if (input.launchKind === "consult" && (input.subject.kind !== "person" || !input.sessionId)) {
    throw new Error("consult reservations need a person subject and a session id");
  }
  if (input.launchKind === "self" && input.subject.kind !== "self") throw new Error("self reservations must use the self subject");
}

export class PortOrgBudgetStore implements OrgBudgetStore {
  private readonly db: DbPort;
  private readonly keyring: RequesterHmacKeyring | null;
  private readonly newId: () => string;
  /** トランザクションの外の 1 文の読み書き。 */
  private readonly direct: BudgetRepos;

  constructor(deps: PortOrgBudgetStoreDeps) {
    this.db = deps.db;
    this.keyring = deps.keyring;
    this.newId = deps.newId ?? randomUUID;
    this.direct = reposOn(deps.db);
  }

  /**
   * 書き込みのトランザクション (SQLite は `BEGIN IMMEDIATE`、 Postgres は READ COMMITTED)。 中では渡した repo だけを使う。
   * 段の鍵のロックは渡した tx で取る (port-port-budget-locks.ts)。
   */
  private write<T>(run: (repos: BudgetRepos, tx: DbTransaction) => Promise<T>): Promise<T> {
    return this.db.transaction((tx) => run(reposOn(tx), tx), { mode: "write" });
  }

  /** DB に鍵の版が 1 つでもあるか (もう鍵を使ったことがあるか。 鍵ファイルを作ってよいかの判定に使う)。 */
  async hasKeyVersions(): Promise<boolean> {
    return (await this.direct.keys.list()).length > 0;
  }

  /** 読んだ鍵の版を「有効」として台帳に足す (起動時に 1 回)。 足した版を返す。 */
  async syncKeyVersions(nowMs: number): Promise<number[]> {
    const versions = this.keyring?.versions() ?? [];
    return this.write(async ({ keys }) => {
      const added: number[] = [];
      for (const version of versions) if (await keys.ensure(version, nowMs)) added.push(version);
      return added;
    });
  }

  async resolveRequester(input: { nowMs: number; platform: RequesterPlatform; requesterId: string; companyId: string }): Promise<RequesterResolution> {
    return this.write(async ({ keys: keyRepo, people, config, refusals }, tx): Promise<RequesterResolution> => {
      // 会社の今日の新しい依頼者の数と、 同じ人の行の二重の作成を守る。
      await lockBudgetTiers(tx, [budgetTierKey({ kind: "company", companyId: input.companyId })]);
      const keyring = this.keyring;
      const plan = planKeyVersions(await keyRepo.list(), keyring?.versions() ?? []);
      if (!keyring || plan.writeVersion === null || plan.missingVersions.length > 0) {
        await refusals.record({ nowMs: input.nowMs, reason: "requester_key_unavailable", stage: "launch", tierKey: null, companyId: input.companyId, requesterHmac: null, sessionId: null });
        return { ok: false, reason: "requester_key_unavailable" };
      }
      const current = keyring.digest(plan.writeVersion, input.platform, input.requesterId);
      const digests = plan.matchVersions.map((version) => version === current.version ? current : keyring.digest(version, input.platform, input.requesterId));
      const requester = { hmac: current.hmac, keyVersion: current.version };
      const link = await people.findLink(input.companyId, digests);
      if (link) {
        if (link.key_version !== current.version || link.hmac !== current.hmac) await people.rekeyLink(link.id, current, input.nowMs);
        await people.touch(link.person_id, input.nowMs);
        const person = (await config.getPerson(link.person_id)) ?? newcomerPersonConfig(link.person_id, input.companyId);
        return { ok: true, person, requester, created: false };
      }
      const periodKeys = budgetPeriodKeys(input.nowMs);
      const cap = maxNewRequestersPerDay(await config.getCompany(input.companyId), input.companyId);
      if (!newRequesterAllowed(await people.countCreatedOn(input.companyId, periodKeys.day), cap)) {
        await refusals.record({ nowMs: input.nowMs, reason: "new_requester_cap", stage: "launch", tierKey: budgetTierKey({ kind: "company", companyId: input.companyId }), companyId: input.companyId, requesterHmac: current.hmac, sessionId: null });
        return { ok: false, reason: "new_requester_cap" };
      }
      const personId = this.newId();
      await people.create({ personId, linkId: this.newId(), companyId: input.companyId, platform: input.platform, digest: current, nowMs: input.nowMs, dayKey: periodKeys.day });
      return { ok: true, person: newcomerPersonConfig(personId, input.companyId), requester, created: true };
    });
  }

  async newRequesterCount(input: { nowMs: number; companyId: string }): Promise<{ createdToday: number; cap: number }> {
    return {
      createdToday: await this.direct.people.countCreatedOn(input.companyId, budgetPeriodKeys(input.nowMs).day),
      cap: maxNewRequestersPerDay(await this.direct.config.getCompany(input.companyId), input.companyId),
    };
  }

  /** 主体の上限を設定から解決する (トランザクションの中で呼ぶ)。 */
  private async resolve(config: OrgBudgetConfigRepo, vendor: OrgBudgetVendor, subject: BudgetSubject): Promise<LimitResolution> {
    return resolveSubjectLimits({
      vendor,
      subject,
      org: await config.getOrg(vendor),
      company: await config.getCompany(subjectCompanyId(subject)),
      person: subject.kind === "person" ? await config.getPerson(subject.personId) : null,
      self: await config.getSelf(),
    });
  }

  /** 各段の「精算済み + 予約中」 (トランザクションの中で呼ぶ)。 */
  private async tierUsages(usage: OrgBudgetUsageRepo, resolution: LimitResolution, keys: BudgetPeriodKeys, sessionId: string | null): Promise<TierUsage[]> {
    if (!resolution.ok) return [];
    const tiers: TierUsage[] = [];
    for (const limits of resolution.tiers) {
      const tierKey = budgetTierKey(limits.tier);
      tiers.push({
        limits,
        day: await usage.used({ tierKey, periodKind: "day", periodKey: keys.day }),
        month: await usage.used({ tierKey, periodKind: "month", periodKey: keys.month }),
        session: limits.session ? (sessionId ? await usage.used({ tierKey, periodKind: "session", periodKey: sessionId }) : ZERO_AMOUNT) : null,
      });
    }
    return tiers;
  }

  async usageSnapshot(input: { nowMs: number; vendor: OrgBudgetVendor; subject: BudgetSubject; sessionId: string | null }): Promise<UsageSnapshot> {
    // 同じスナップショットで読む (読み取りのトランザクション)。
    return this.db.transaction(async (tx): Promise<UsageSnapshot> => {
      const { config, usage } = reposOn(tx);
      const resolution = await this.resolve(config, input.vendor, input.subject);
      return { stopped: await config.isStopped(), resolution, tiers: await this.tierUsages(usage, resolution, budgetPeriodKeys(input.nowMs), input.sessionId) };
    }, { mode: "read" });
  }

  async reserve(input: ReserveInput): Promise<ReserveResult> {
    assertLaunchSubject(input);
    return this.write(async ({ config, people, usage, ledger, refusals }, tx): Promise<ReserveResult> => {
      // 組織・会社・主体の段を、 合計を読む前にロックする。
      await lockBudgetTiers(tx, subjectTiers(input.subject, input.vendor).map(budgetTierKey));
      const keys = budgetPeriodKeys(input.nowMs);
      const subjectPersonMissing = input.subject.kind === "person" && !(await people.get(input.subject.personId));
      const resolution = await this.resolve(config, input.vendor, input.subject);
      const verdict = subjectPersonMissing
        ? { ok: false as const, reason: "uncountable" as const, tierKey: null }
        : decideReservation({
          stopped: await config.isStopped(), resolution, tiers: await this.tierUsages(usage, resolution, keys, input.sessionId), request: input.estimate,
        });
      if (!verdict.ok || !input.estimate) {
        const reason = verdict.ok ? "uncountable" : verdict.reason;
        const tierKey = verdict.ok ? null : verdict.tierKey;
        await refusals.record({
          nowMs: input.nowMs, reason, stage: "call", tierKey, companyId: subjectCompanyId(input.subject),
          requesterHmac: input.requester?.hmac ?? null, sessionId: input.sessionId,
        });
        return { ok: false, reason, tierKey };
      }
      const [orgTier, companyTier, subjectTier] = subjectTiers(input.subject, input.vendor).map(budgetTierKey) as [string, string, string];
      const expiresAtMs = input.nowMs + (input.ttlMs ?? ORG_BUDGET_DEFAULTS.reservationTtlMs);
      const row: OrgBudgetReservationRow = {
        id: this.newId(), created_at: input.nowMs, expires_at: expiresAtMs, session_id: input.sessionId, launch_kind: input.launchKind,
        vendor: input.vendor, model: input.model, org_tier: orgTier, company_tier: companyTier, subject_tier: subjectTier,
        day_key: keys.day, month_key: keys.month, micro_usd: input.estimate.microUsd, turns: input.estimate.turns,
        price_version: priceTableVersion(), requester_hmac: input.requester?.hmac ?? null, requester_key_version: input.requester?.keyVersion ?? null,
      };
      await ledger.insertReservation(row);
      await usage.apply(usageCells(cellSourceOf(row)), { settled: ZERO_AMOUNT, reserved: input.estimate }, input.nowMs);
      if (input.subject.kind === "person") await people.touch(input.subject.personId, input.nowMs);
      return { ok: true, reservationId: row.id, expiresAtMs };
    });
  }

  /** 予約を台帳の行に置き換え、 集計を予約から精算済みへ移す (トランザクションの中で呼ぶ)。 */
  private async finalize(
    { ledger, usage }: Pick<BudgetRepos, "ledger" | "usage">,
    reservation: OrgBudgetReservationRow,
    input: { atMs: number; model: string; usage: SettleInput["usage"]; settled: BudgetAmount; estimated: boolean; priceVersion: string },
  ): Promise<void> {
    await ledger.insertLedger({
      reservation, atMs: input.atMs, model: input.model, usage: input.usage, microUsd: input.settled.microUsd, turns: input.settled.turns,
      priceVersion: input.priceVersion, estimated: input.estimated,
    });
    const reserved: BudgetAmount = { microUsd: reservation.micro_usd, turns: reservation.turns };
    const delta: UsageCellTotals = { settled: input.settled, reserved: { microUsd: -reserved.microUsd, turns: -reserved.turns } };
    await usage.apply(usageCells(cellSourceOf(reservation)), delta, input.atMs);
    await ledger.deleteReservation(reservation.id);
  }

  async settle(input: SettleInput): Promise<SettleResult> {
    return this.write(async (repos, tx): Promise<SettleResult> => {
      // 段は予約の行を読まないと分からない: 読む → ロック → 読み直す (その間に別の精算・期限切れが済ませていれば not_found)。
      const seen = await repos.ledger.getReservation(input.reservationId);
      if (!seen) return { ok: false, reason: "not_found" };
      await lockBudgetTiers(tx, reservationTiers(seen));
      const reservation = await repos.ledger.getReservation(input.reservationId);
      if (!reservation) return { ok: false, reason: "not_found" };
      const reserved: BudgetAmount = { microUsd: reservation.micro_usd, turns: reservation.turns };
      const price = isVendor(reservation.vendor) ? orgKeyPrice(reservation.vendor, input.model) : null;
      const actual = input.usage ? actualCallCostMicroUsd(price, input.usage) : null;
      const settled = settleReservation(reserved, actual);
      await this.finalize(repos, reservation, {
        atMs: input.nowMs, model: input.model, usage: input.usage, settled: settled.amount, estimated: settled.estimated,
        priceVersion: settled.estimated ? reservation.price_version : priceTableVersion(),
      });
      return { ok: true, ledgerId: reservation.id, microUsd: settled.amount.microUsd, estimated: settled.estimated };
    });
  }

  async expireReservations(nowMs: number): Promise<ExpireResult> {
    return this.write(async (repos, tx): Promise<ExpireResult> => {
      // 対象の予約の段を全部まとめてロックしてから読み直す。 読み直しで増えた予約 (段をロックしていない) は次の回に回す。
      const seen = await repos.ledger.expiredReservations(nowMs);
      if (seen.length === 0) return { expired: 0 };
      await lockBudgetTiers(tx, seen.flatMap(reservationTiers));
      const seenIds = new Set(seen.map((reservation) => reservation.id));
      const expired = (await repos.ledger.expiredReservations(nowMs)).filter((reservation) => seenIds.has(reservation.id));
      for (const reservation of expired) {
        const settled = settleExpiredReservation({ microUsd: reservation.micro_usd, turns: reservation.turns });
        await this.finalize(repos, reservation, {
          atMs: nowMs, model: reservation.model, usage: null, settled: settled.amount, estimated: true, priceVersion: reservation.price_version,
        });
      }
      return { expired: expired.length };
    });
  }

  async reconcileUsage(input: { nowMs: number; sinceMs: number }): Promise<ReconcileResult> {
    return this.write(async ({ ledger, usage }, tx): Promise<ReconcileResult> => {
      const since = budgetPeriodKeys(input.sinceMs);
      // 書き直しうる升目の段は読まないと分からない: 読む → 全体の鍵と段をまとめてロック → 読み直す。 読み直しで
      // 増えた段 (ロックしていない) の升目は書き直さず、 次の回の照合に回す。
      const first = await this.reconcilePlan(ledger, usage, since);
      const locked = new Set([...first.expected.values(), ...first.stored].map((cell) => cell.tierKey));
      await lockBudgetTiers(tx, locked, [RECONCILE_LOCK_KEY]);
      const { expected, stored } = await this.reconcilePlan(ledger, usage, since);
      const corrected: UsageCell[] = [];
      const same = (a: UsageCellTotals, b: UsageCellTotals): boolean =>
        a.settled.microUsd === b.settled.microUsd && a.settled.turns === b.settled.turns && a.reserved.microUsd === b.reserved.microUsd && a.reserved.turns === b.reserved.turns;
      const zero: UsageCellTotals = { settled: ZERO_AMOUNT, reserved: ZERO_AMOUNT };
      const seen = new Set<string>();
      for (const row of stored) {
        const id = usageCellId(row);
        seen.add(id);
        const want = expected.get(id) ?? zero;
        if (locked.has(row.tierKey) && !same(row, want)) {
          await usage.overwrite(row, want, input.nowMs);
          corrected.push({ tierKey: row.tierKey, periodKind: row.periodKind, periodKey: row.periodKey });
        }
      }
      for (const [id, want] of expected) {
        if (seen.has(id) || same(want, zero) || !locked.has(want.tierKey)) continue;
        await usage.overwrite(want, want, input.nowMs);
        corrected.push({ tierKey: want.tierKey, periodKind: want.periodKind, periodKey: want.periodKey });
      }
      return { checked: new Set([...seen, ...expected.keys()]).size, corrected };
    });
  }

  /** 照合の材料: 台帳と予約から作り直した升目と、 保存してある升目 (トランザクションの中で呼ぶ)。 */
  private async reconcilePlan(
    ledger: OrgBudgetLedgerRepo,
    usage: OrgBudgetUsageRepo,
    since: BudgetPeriodKeys,
  ): Promise<{ expected: Map<string, UsageCell & UsageCellTotals>; stored: Awaited<ReturnType<OrgBudgetUsageRepo["listForReconcile"]>> }> {
    const expected = new Map<string, UsageCell & UsageCellTotals>();
    const add = (cells: UsageCell[], settled: BudgetAmount, reserved: BudgetAmount): void => {
      for (const cell of cells) {
        // 日の升目は since の日から後だけを見る (月の鍵で取った行には、 その月の since より前の日も入る)。
        if (cell.periodKind === "day" && cell.periodKey < since.day) continue;
        const id = usageCellId(cell);
        const totals = expected.get(id) ?? { ...cell, settled: { ...ZERO_AMOUNT }, reserved: { ...ZERO_AMOUNT } };
        totals.settled = { microUsd: totals.settled.microUsd + settled.microUsd, turns: totals.settled.turns + settled.turns };
        totals.reserved = { microUsd: totals.reserved.microUsd + reserved.microUsd, turns: totals.reserved.turns + reserved.turns };
        expected.set(id, totals);
      }
    };
    for (const row of await ledger.ledgerSince(since.month)) add(usageCells(cellSourceOf(row)), { microUsd: row.micro_usd, turns: row.turns }, ZERO_AMOUNT);
    for (const row of await ledger.reservationsSince(since.month)) add(usageCells(cellSourceOf(row)), ZERO_AMOUNT, { microUsd: row.micro_usd, turns: row.turns });

    const sessionKeys = [...expected.values()].filter((cell) => cell.periodKind === "session").map((cell) => cell.periodKey);
    // セッションは月をまたぎうるので、 照合するセッションの升目は since より前の台帳の行も足して作り直す。
    for (const row of await ledger.ledgerForSessionsBefore(sessionKeys, since.month)) {
      add(usageCells(cellSourceOf(row)).filter((cell) => cell.periodKind === "session"), { microUsd: row.micro_usd, turns: row.turns }, ZERO_AMOUNT);
    }
    return { expected, stored: await usage.listForReconcile(since.day, since.month, sessionKeys) };
  }

  async recordRefusal(input: RefusalInput): Promise<void> {
    await this.direct.refusals.record(input);
  }

  async isStopped(): Promise<boolean> {
    return this.direct.config.isStopped();
  }

  async launchLimits(companyId: string): Promise<LaunchLimits> {
    const company = await this.direct.config.getCompany(companyId);
    return { maxSessionsPerPerson: maxSessionsPerPerson(company), maxSessions: company?.maxSessions ?? null };
  }

  async setStopped(input: { nowMs: number; stopped: boolean; reason: string }): Promise<void> {
    await this.direct.config.setStopped(input.stopped, input.reason, input.nowMs);
  }
}
