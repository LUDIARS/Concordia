/**
 * 組織キー予算の保存の口 (OrgBudgetStore) の SQLite の実装 (adapter)。
 *
 * - 書き込みのトランザクションは `BEGIN IMMEDIATE` で始める。 本体と chat-worker が同じ DB を開いても、 「合計を読む → 判定 →
 *   予約を書く」の間はほかの書き手が待つので、 並行しても上限を超えない (§6.3、 F5a)。
 * - 判定は純関数 (budget-limits・budget-admission・budget-settlement) が行い、 ここは行の読み書きと順番だけを持つ。
 * - 集計 (org_budget_usage) は予約・精算・期限切れと同じトランザクションで更新し、 夜の照合で台帳と予約から作り直す。
 * - 依頼者は鍵の束 (RequesterHmacKeyring) で HMAC にしてから扱う。 照合すべき版の鍵が無ければ受けない (fail-closed)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1〜§6.4・§10.1・§10.2
 */
import { randomUUID } from "node:crypto";
import type Database from "better-sqlite3";
import { orgKeyPrice, priceTableVersion } from "../cost/price-table.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { OrgBudgetHmacKeysRepo } from "../db/org-budget-hmac-keys-repo.js";
import { cellSourceOf, OrgBudgetLedgerRepo, type OrgBudgetReservationRow } from "../db/org-budget-ledger-repo.js";
import { OrgBudgetPeopleRepo } from "../db/org-budget-people-repo.js";
import { OrgBudgetRefusalsRepo } from "../db/org-budget-refusals-repo.js";
import { OrgBudgetUsageRepo, type UsageCellTotals } from "../db/org-budget-usage-repo.js";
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

export interface SqliteOrgBudgetStoreDeps {
  db: Database.Database;
  /** 管制の鍵の束。 無ければ依頼者を受けない (Cc 自身の枠は使える)。 */
  keyring: RequesterHmacKeyring | null;
  /** 行の ID を作る (テストで決定的にするため注入できる)。 */
  newId?: () => string;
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

export class SqliteOrgBudgetStore implements OrgBudgetStore {
  private readonly db: Database.Database;
  private readonly keyring: RequesterHmacKeyring | null;
  private readonly newId: () => string;
  private readonly config: OrgBudgetConfigRepo;
  private readonly keys: OrgBudgetHmacKeysRepo;
  private readonly people: OrgBudgetPeopleRepo;
  private readonly usage: OrgBudgetUsageRepo;
  private readonly ledger: OrgBudgetLedgerRepo;
  private readonly refusals: OrgBudgetRefusalsRepo;

  constructor(deps: SqliteOrgBudgetStoreDeps) {
    this.db = deps.db;
    this.keyring = deps.keyring;
    this.newId = deps.newId ?? randomUUID;
    this.config = new OrgBudgetConfigRepo(deps.db);
    this.keys = new OrgBudgetHmacKeysRepo(deps.db);
    this.people = new OrgBudgetPeopleRepo(deps.db);
    this.usage = new OrgBudgetUsageRepo(deps.db);
    this.ledger = new OrgBudgetLedgerRepo(deps.db);
    this.refusals = new OrgBudgetRefusalsRepo(deps.db);
  }

  /** 書き込みのトランザクション (`BEGIN IMMEDIATE`)。 */
  private write<T>(fn: () => T): T {
    return this.db.transaction(fn).immediate();
  }

  /** DB に鍵の版が 1 つでもあるか (もう鍵を使ったことがあるか。 鍵ファイルを作ってよいかの判定に使う)。 */
  hasKeyVersions(): boolean {
    return this.keys.list().length > 0;
  }

  /** 読んだ鍵の版を「有効」として台帳に足す (起動時に 1 回)。 足した版を返す。 */
  syncKeyVersions(nowMs: number): number[] {
    const versions = this.keyring?.versions() ?? [];
    return this.write(() => versions.filter((version) => this.keys.ensure(version, nowMs)));
  }

  async resolveRequester(input: { nowMs: number; platform: RequesterPlatform; requesterId: string; companyId: string }): Promise<RequesterResolution> {
    return this.write((): RequesterResolution => {
      const keyring = this.keyring;
      const plan = planKeyVersions(this.keys.list(), keyring?.versions() ?? []);
      if (!keyring || plan.writeVersion === null || plan.missingVersions.length > 0) {
        this.refusals.record({ nowMs: input.nowMs, reason: "requester_key_unavailable", stage: "launch", tierKey: null, companyId: input.companyId, requesterHmac: null, sessionId: null });
        return { ok: false, reason: "requester_key_unavailable" };
      }
      const current = keyring.digest(plan.writeVersion, input.platform, input.requesterId);
      const digests = plan.matchVersions.map((version) => version === current.version ? current : keyring.digest(version, input.platform, input.requesterId));
      const requester = { hmac: current.hmac, keyVersion: current.version };
      const link = this.people.findLink(input.companyId, digests);
      if (link) {
        if (link.key_version !== current.version || link.hmac !== current.hmac) this.people.rekeyLink(link.id, current, input.nowMs);
        this.people.touch(link.person_id, input.nowMs);
        const person = this.config.getPerson(link.person_id) ?? newcomerPersonConfig(link.person_id, input.companyId);
        return { ok: true, person, requester, created: false };
      }
      const keys = budgetPeriodKeys(input.nowMs);
      const cap = maxNewRequestersPerDay(this.config.getCompany(input.companyId), input.companyId);
      if (!newRequesterAllowed(this.people.countCreatedOn(input.companyId, keys.day), cap)) {
        this.refusals.record({ nowMs: input.nowMs, reason: "new_requester_cap", stage: "launch", tierKey: budgetTierKey({ kind: "company", companyId: input.companyId }), companyId: input.companyId, requesterHmac: current.hmac, sessionId: null });
        return { ok: false, reason: "new_requester_cap" };
      }
      const personId = this.newId();
      this.people.create({ personId, linkId: this.newId(), companyId: input.companyId, platform: input.platform, digest: current, nowMs: input.nowMs, dayKey: keys.day });
      return { ok: true, person: newcomerPersonConfig(personId, input.companyId), requester, created: true };
    });
  }

  async newRequesterCount(input: { nowMs: number; companyId: string }): Promise<{ createdToday: number; cap: number }> {
    return {
      createdToday: this.people.countCreatedOn(input.companyId, budgetPeriodKeys(input.nowMs).day),
      cap: maxNewRequestersPerDay(this.config.getCompany(input.companyId), input.companyId),
    };
  }

  /** 主体の上限を設定から解決する (トランザクションの中で呼ぶ)。 */
  private resolve(vendor: OrgBudgetVendor, subject: BudgetSubject): LimitResolution {
    return resolveSubjectLimits({
      vendor,
      subject,
      org: this.config.getOrg(vendor),
      company: this.config.getCompany(subjectCompanyId(subject)),
      person: subject.kind === "person" ? this.config.getPerson(subject.personId) : null,
      self: this.config.getSelf(),
    });
  }

  /** 各段の「精算済み + 予約中」 (トランザクションの中で呼ぶ)。 */
  private tierUsages(resolution: LimitResolution, keys: BudgetPeriodKeys, sessionId: string | null): TierUsage[] {
    if (!resolution.ok) return [];
    return resolution.tiers.map((limits) => {
      const tierKey = budgetTierKey(limits.tier);
      return {
        limits,
        day: this.usage.used({ tierKey, periodKind: "day", periodKey: keys.day }),
        month: this.usage.used({ tierKey, periodKind: "month", periodKey: keys.month }),
        session: limits.session ? (sessionId ? this.usage.used({ tierKey, periodKind: "session", periodKey: sessionId }) : ZERO_AMOUNT) : null,
      };
    });
  }

  async usageSnapshot(input: { nowMs: number; vendor: OrgBudgetVendor; subject: BudgetSubject; sessionId: string | null }): Promise<UsageSnapshot> {
    return this.db.transaction((): UsageSnapshot => {
      const resolution = this.resolve(input.vendor, input.subject);
      return { stopped: this.config.isStopped(), resolution, tiers: this.tierUsages(resolution, budgetPeriodKeys(input.nowMs), input.sessionId) };
    }).deferred();
  }

  async reserve(input: ReserveInput): Promise<ReserveResult> {
    assertLaunchSubject(input);
    return this.write((): ReserveResult => {
      const keys = budgetPeriodKeys(input.nowMs);
      const subjectPersonMissing = input.subject.kind === "person" && !this.people.get(input.subject.personId);
      const resolution = this.resolve(input.vendor, input.subject);
      const verdict = subjectPersonMissing
        ? { ok: false as const, reason: "uncountable" as const, tierKey: null }
        : decideReservation({ stopped: this.config.isStopped(), resolution, tiers: this.tierUsages(resolution, keys, input.sessionId), request: input.estimate });
      if (!verdict.ok || !input.estimate) {
        const reason = verdict.ok ? "uncountable" : verdict.reason;
        const tierKey = verdict.ok ? null : verdict.tierKey;
        this.refusals.record({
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
      this.ledger.insertReservation(row);
      this.usage.apply(usageCells(cellSourceOf(row)), { settled: ZERO_AMOUNT, reserved: input.estimate }, input.nowMs);
      if (input.subject.kind === "person") this.people.touch(input.subject.personId, input.nowMs);
      return { ok: true, reservationId: row.id, expiresAtMs };
    });
  }

  /** 予約を台帳の行に置き換え、 集計を予約から精算済みへ移す (トランザクションの中で呼ぶ)。 */
  private finalize(reservation: OrgBudgetReservationRow, input: { atMs: number; model: string; usage: SettleInput["usage"]; settled: BudgetAmount; estimated: boolean; priceVersion: string }): void {
    this.ledger.insertLedger({
      reservation, atMs: input.atMs, model: input.model, usage: input.usage, microUsd: input.settled.microUsd, turns: input.settled.turns,
      priceVersion: input.priceVersion, estimated: input.estimated,
    });
    const reserved: BudgetAmount = { microUsd: reservation.micro_usd, turns: reservation.turns };
    const delta: UsageCellTotals = { settled: input.settled, reserved: { microUsd: -reserved.microUsd, turns: -reserved.turns } };
    this.usage.apply(usageCells(cellSourceOf(reservation)), delta, input.atMs);
    this.ledger.deleteReservation(reservation.id);
  }

  async settle(input: SettleInput): Promise<SettleResult> {
    return this.write((): SettleResult => {
      const reservation = this.ledger.getReservation(input.reservationId);
      if (!reservation) return { ok: false, reason: "not_found" };
      const reserved: BudgetAmount = { microUsd: reservation.micro_usd, turns: reservation.turns };
      const price = isVendor(reservation.vendor) ? orgKeyPrice(reservation.vendor, input.model) : null;
      const actual = input.usage ? actualCallCostMicroUsd(price, input.usage) : null;
      const settled = settleReservation(reserved, actual);
      this.finalize(reservation, {
        atMs: input.nowMs, model: input.model, usage: input.usage, settled: settled.amount, estimated: settled.estimated,
        priceVersion: settled.estimated ? reservation.price_version : priceTableVersion(),
      });
      return { ok: true, ledgerId: reservation.id, microUsd: settled.amount.microUsd, estimated: settled.estimated };
    });
  }

  async expireReservations(nowMs: number): Promise<ExpireResult> {
    return this.write((): ExpireResult => {
      const expired = this.ledger.expiredReservations(nowMs);
      for (const reservation of expired) {
        const settled = settleExpiredReservation({ microUsd: reservation.micro_usd, turns: reservation.turns });
        this.finalize(reservation, {
          atMs: nowMs, model: reservation.model, usage: null, settled: settled.amount, estimated: true, priceVersion: reservation.price_version,
        });
      }
      return { expired: expired.length };
    });
  }

  async reconcileUsage(input: { nowMs: number; sinceMs: number }): Promise<ReconcileResult> {
    return this.write((): ReconcileResult => {
      const since = budgetPeriodKeys(input.sinceMs);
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
      for (const row of this.ledger.ledgerSince(since.month)) add(usageCells(cellSourceOf(row)), { microUsd: row.micro_usd, turns: row.turns }, ZERO_AMOUNT);
      for (const row of this.ledger.reservationsSince(since.month)) add(usageCells(cellSourceOf(row)), ZERO_AMOUNT, { microUsd: row.micro_usd, turns: row.turns });

      const sessionKeys = [...expected.values()].filter((cell) => cell.periodKind === "session").map((cell) => cell.periodKey);
      // セッションは月をまたぎうるので、 照合するセッションの升目は since より前の台帳の行も足して作り直す。
      for (const row of this.ledger.ledgerForSessionsBefore(sessionKeys, since.month)) {
        add(usageCells(cellSourceOf(row)).filter((cell) => cell.periodKind === "session"), { microUsd: row.micro_usd, turns: row.turns }, ZERO_AMOUNT);
      }
      const stored = this.usage.listForReconcile(since.day, since.month, sessionKeys);
      const corrected: UsageCell[] = [];
      const same = (a: UsageCellTotals, b: UsageCellTotals): boolean =>
        a.settled.microUsd === b.settled.microUsd && a.settled.turns === b.settled.turns && a.reserved.microUsd === b.reserved.microUsd && a.reserved.turns === b.reserved.turns;
      const zero: UsageCellTotals = { settled: ZERO_AMOUNT, reserved: ZERO_AMOUNT };
      const seen = new Set<string>();
      for (const row of stored) {
        const id = usageCellId(row);
        seen.add(id);
        const want = expected.get(id) ?? zero;
        if (!same(row, want)) {
          this.usage.overwrite(row, want, input.nowMs);
          corrected.push({ tierKey: row.tierKey, periodKind: row.periodKind, periodKey: row.periodKey });
        }
      }
      for (const [id, want] of expected) {
        if (seen.has(id) || same(want, zero)) continue;
        this.usage.overwrite(want, want, input.nowMs);
        corrected.push({ tierKey: want.tierKey, periodKind: want.periodKind, periodKey: want.periodKey });
      }
      return { checked: new Set([...seen, ...expected.keys()]).size, corrected };
    });
  }

  async recordRefusal(input: RefusalInput): Promise<void> {
    this.write(() => this.refusals.record(input));
  }

  async isStopped(): Promise<boolean> {
    return this.config.isStopped();
  }

  async launchLimits(companyId: string): Promise<LaunchLimits> {
    const company = this.config.getCompany(companyId);
    return { maxSessionsPerPerson: maxSessionsPerPerson(company), maxSessions: company?.maxSessions ?? null };
  }

  async setStopped(input: { nowMs: number; stopped: boolean; reason: string }): Promise<void> {
    this.write(() => this.config.setStopped(input.stopped, input.reason, input.nowMs));
  }
}
