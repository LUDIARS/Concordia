/**
 * 組織キー予算の管理の口 (OrgBudgetAdmin) の SQLite の実装 (adapter)。
 *
 * - 書き込みは `BEGIN IMMEDIATE` のトランザクションで「今の設定を読む → 検査 → 書く → 管理の記録を書く」を 1 本にする。
 * - 上限の保存は validateBudgetConfig で検査する (負の値・必須の上限の欠け・会社が組織を超える・人の既定が会社を超える・
 *   CC-OKB-INV-04 の取り置き)。 必須の欠けは、 保存しようとした段の分だけを見る (ほかの子会社がまだ未設定でも、 組織の段は先に入れられる)。
 * - 人の行をまとめる・分けるのは持ち主の操作だけ (§5.2。 Cc は名前・表示名の一致で自動にまとめない)。
 * - ひも付けの ID は本文で受け、 有効の最新の版の鍵で HMAC にして保存する。 生の ID は表にも管理の記録にも書かない (CC-OKB-INV-07)。
 *
 * - 本人から残りを聞かれた持ち主が行を探す口 (findPeopleByRequester、 §7.2・D7) も、 受けた ID を HMAC にして引くだけで書かない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §5.2・§7.1・§7.2・§7.3・§10.2
 */
import { randomUUID } from "node:crypto";
import type Database from "better-sqlite3";
import { OrgBudgetAdminLogRepo } from "../db/org-budget-admin-log-repo.js";
import { OrgBudgetAdminRepo, type OrgBudgetPersonListRow } from "../db/org-budget-admin-repo.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { OrgBudgetHmacKeysRepo } from "../db/org-budget-hmac-keys-repo.js";
import type { OrgBudgetLedgerRow } from "../db/org-budget-ledger-repo.js";
import { OrgBudgetPeopleRepo } from "../db/org-budget-people-repo.js";
import { OrgBudgetUsageRepo } from "../db/org-budget-usage-repo.js";
import { isValidLimitValue, type BudgetLimit } from "./budget-amount.js";
import { checkOrgReserve, validateBudgetConfig, type BudgetConfigIssue } from "./budget-config-validation.js";
import { resolvePersonLimits, type CompanyTierConfig, type OrgTierConfig, type PersonLimitOverride, type SelfTierConfig } from "./budget-limits.js";
import { budgetPeriodKeys } from "./budget-period.js";
import { budgetTierKey, HEAD_OFFICE_COMPANY_ID, isHeadOffice, ORG_BUDGET_VENDORS } from "./budget-tier.js";
import type {
  AdminLogView, AdminWriteResult, CompanyView, HmacKeyView, LedgerView, OrgBudgetAdmin, OrgView, Paged, PeopleLookupView, PersonLimitsPatch, PersonLinkView, PersonView,
  RefusalView, TierUsageView,
} from "./org-budget-admin.js";
import { isValidRequesterId, planKeyVersions, type HmacKeyState, type RequesterHmacKeyring, type RequesterPlatform } from "./requester-hmac.js";

export interface OrgBudgetCompany {
  id: string;
  name: string;
}

export interface SqliteOrgBudgetAdminDeps {
  db: Database.Database;
  /** 管制の鍵の束 (起動時に env から取り出したもの)。 無ければひも付けを足せない。 */
  keyring: () => RequesterHmacKeyring | null;
  /** 登録された子会社 (本社は含めない)。 子会社の会社の段の月は必須 (CC-OKB-INV-03)。 */
  subsidiaries: () => readonly OrgBudgetCompany[];
  newId?: () => string;
}

export const HEAD_OFFICE_NAME = "本社";

/** 状態の移り方。 漏えいはどこからでも付けられ、 廃止は終わり。 */
const KEY_TRANSITIONS: Record<HmacKeyState, readonly HmacKeyState[]> = {
  active: ["retiring", "retired", "leaked"],
  retiring: ["active", "retired", "leaked"],
  leaked: ["retired"],
  retired: [],
};

function limitIssues(limit: BudgetLimit | undefined, field: string): BudgetConfigIssue[] {
  if (!limit) return [];
  return [
    ...(isValidLimitValue(limit.microUsd) ? [] : [{ code: "invalid_value" as const, field: `${field}.microUsd` }]),
    ...(isValidLimitValue(limit.turns) ? [] : [{ code: "invalid_value" as const, field: `${field}.turns` }]),
  ];
}

function overrideIssues(override: PersonLimitOverride, personId: string): BudgetConfigIssue[] {
  const at = `person.${personId}`;
  const issues = [...limitIssues(override.day, `${at}.day`), ...limitIssues(override.month, `${at}.month`), ...limitIssues(override.session, `${at}.session`)];
  // 人の月の USD は必須 (上書きで外すと、 その人は組織キーで呼べなくなるので、 0 を入れてもらう)。
  if (override.month && override.month.microUsd === null) issues.push({ code: "invalid_value", field: `${at}.month.microUsd` });
  return issues;
}

export class SqliteOrgBudgetAdmin implements OrgBudgetAdmin {
  private readonly db: Database.Database;
  private readonly deps: SqliteOrgBudgetAdminDeps;
  private readonly newId: () => string;
  private readonly config: OrgBudgetConfigRepo;
  private readonly keys: OrgBudgetHmacKeysRepo;
  private readonly peopleRepo: OrgBudgetPeopleRepo;
  private readonly admin: OrgBudgetAdminRepo;
  private readonly usage: OrgBudgetUsageRepo;
  private readonly log: OrgBudgetAdminLogRepo;

  constructor(deps: SqliteOrgBudgetAdminDeps) {
    this.deps = deps;
    this.db = deps.db;
    this.newId = deps.newId ?? randomUUID;
    this.config = new OrgBudgetConfigRepo(deps.db);
    this.keys = new OrgBudgetHmacKeysRepo(deps.db);
    this.peopleRepo = new OrgBudgetPeopleRepo(deps.db);
    this.admin = new OrgBudgetAdminRepo(deps.db);
    this.usage = new OrgBudgetUsageRepo(deps.db);
    this.log = new OrgBudgetAdminLogRepo(deps.db);
  }

  private write<T>(fn: () => T): T {
    return this.db.transaction(fn).immediate();
  }

  private tierUsage(tierKey: string, nowMs: number): TierUsageView {
    const keys = budgetPeriodKeys(nowMs);
    return {
      day: this.usage.get({ tierKey, periodKind: "day", periodKey: keys.day }),
      month: this.usage.get({ tierKey, periodKind: "month", periodKey: keys.month }),
    };
  }

  private allOrgs(): OrgTierConfig[] {
    return ORG_BUDGET_VENDORS.map((vendor) => this.config.getOrg(vendor)).filter((org): org is OrgTierConfig => org !== null);
  }

  /** 保存しようとした設定を今の設定に重ねて検査する。 */
  private validate(input: { org?: OrgTierConfig; company?: CompanyTierConfig }): BudgetConfigIssue[] {
    const orgs = this.allOrgs().filter((org) => org.vendor !== input.org?.vendor);
    if (input.org) orgs.push(input.org);
    const companies = this.config.listCompanies().filter((company) => company.companyId !== input.company?.companyId);
    if (input.company) companies.push(input.company);
    const subsidiaryIds = input.company && !isHeadOffice(input.company.companyId) ? [input.company.companyId] : [];
    return validateBudgetConfig({ orgs, companies, subsidiaryIds });
  }

  async orgs(nowMs: number): Promise<OrgView[]> {
    const companies = this.config.listCompanies();
    return ORG_BUDGET_VENDORS.map((vendor) => {
      const config = this.config.getOrg(vendor);
      return {
        vendor, config,
        usage: this.tierUsage(budgetTierKey({ kind: "org", vendor }), nowMs),
        reserveIssue: config ? checkOrgReserve(config, companies) : null,
      };
    });
  }

  async putOrg(input: { nowMs: number; config: OrgTierConfig; reason: string }): Promise<AdminWriteResult> {
    return this.write((): AdminWriteResult => {
      const issues = this.validate({ org: input.config });
      if (issues.length > 0) return { ok: false, error: "invalid_config", issues };
      const before = this.config.getOrg(input.config.vendor);
      this.config.putOrg(input.config, input.nowMs);
      this.log.append({ at: input.nowMs, action: "org.put", target: budgetTierKey({ kind: "org", vendor: input.config.vendor }), before, after: input.config, reason: input.reason });
      return { ok: true };
    });
  }

  private companyIndex(): Map<string, OrgBudgetCompany> {
    const index = new Map<string, OrgBudgetCompany>([[HEAD_OFFICE_COMPANY_ID, { id: HEAD_OFFICE_COMPANY_ID, name: HEAD_OFFICE_NAME }]]);
    for (const subsidiary of this.deps.subsidiaries()) if (!isHeadOffice(subsidiary.id)) index.set(subsidiary.id, subsidiary);
    return index;
  }

  async companies(nowMs: number): Promise<CompanyView[]> {
    const index = this.companyIndex();
    const configs = new Map(this.config.listCompanies().map((company) => [company.companyId, company]));
    const ids = [...new Set([...index.keys(), ...configs.keys()])];
    return ids.map((companyId) => {
      const config = configs.get(companyId) ?? null;
      const headOffice = isHeadOffice(companyId);
      return {
        companyId, name: index.get(companyId)?.name ?? companyId, headOffice,
        requiredMissing: !headOffice && config?.month.microUsd == null,
        config, usage: this.tierUsage(budgetTierKey({ kind: "company", companyId }), nowMs),
      };
    });
  }

  async putCompany(input: { nowMs: number; config: CompanyTierConfig; reason: string }): Promise<AdminWriteResult> {
    return this.write((): AdminWriteResult => {
      if (!this.companyIndex().has(input.config.companyId)) return { ok: false, error: "company_not_found" };
      const issues = this.validate({ company: input.config });
      if (issues.length > 0) return { ok: false, error: "invalid_config", issues };
      const before = this.config.getCompany(input.config.companyId);
      this.config.putCompany(input.config, input.nowMs);
      this.log.append({ at: input.nowMs, action: "company.put", target: budgetTierKey({ kind: "company", companyId: input.config.companyId }), before, after: input.config, reason: input.reason });
      return { ok: true };
    });
  }

  async self(nowMs: number): Promise<{ config: SelfTierConfig | null; usage: TierUsageView }> {
    return { config: this.config.getSelf(), usage: this.tierUsage(budgetTierKey({ kind: "self" }), nowMs) };
  }

  async putSelf(input: { nowMs: number; config: SelfTierConfig; reason: string }): Promise<AdminWriteResult> {
    return this.write((): AdminWriteResult => {
      const issues = [...limitIssues(input.config.day, "self.day"), ...limitIssues(input.config.month, "self.month")];
      if (issues.length > 0) return { ok: false, error: "invalid_config", issues };
      const before = this.config.getSelf();
      this.config.putSelf(input.config, input.nowMs);
      this.log.append({ at: input.nowMs, action: "self.put", target: "self", before, after: input.config, reason: input.reason });
      return { ok: true };
    });
  }

  async people(input: { nowMs: number; companyId: string | null; limit: number; offset: number }): Promise<Paged<PersonView>> {
    const { rows, total } = this.admin.listPeople(input);
    return { total, rows: this.personViews(rows, input.nowMs) };
  }

  async findPeopleByRequester(input: { nowMs: number; platform: RequesterPlatform; requesterId: string }): Promise<AdminWriteResult<PeopleLookupView>> {
    if (!isValidRequesterId(input.platform, input.requesterId)) return { ok: false, error: "invalid_requester_id" };
    const keyring = this.deps.keyring();
    const plan = planKeyVersions(this.keys.list(), keyring?.versions() ?? []);
    if (!keyring || plan.matchVersions.length === 0) return { ok: false, error: "requester_key_unavailable" };
    // 照合は全部の版で (§10.2)。 受けた ID はここで HMAC にするだけで、 どこにも書かない (CC-OKB-INV-07)。
    const hmacs = plan.matchVersions.map((version) => keyring.digest(version, input.platform, input.requesterId).hmac);
    return { ok: true, people: this.personViews(this.admin.findPeopleByHmacs(hmacs), input.nowMs), missingVersions: plan.missingVersions };
  }

  /** 人の行に、 解決した上限と今日・今月の使用を添える。 */
  private personViews(rows: readonly OrgBudgetPersonListRow[], nowMs: number): PersonView[] {
    const companies = new Map<string, CompanyTierConfig | null>();
    const companyOf = (id: string): CompanyTierConfig | null => {
      if (!companies.has(id)) companies.set(id, this.config.getCompany(id));
      return companies.get(id) ?? null;
    };
    return rows.map((row) => {
      const person = this.config.getPerson(row.id) ?? { personId: row.id, companyId: row.company_id, verified: row.verified === 1, override: null };
      return {
        id: row.id, companyId: row.company_id, displayName: row.display_name, verified: row.verified === 1, linkCount: row.link_count,
        createdAt: row.created_at, lastUsedAt: row.last_used_at, override: person.override,
        limits: resolvePersonLimits(companyOf(row.company_id), person),
        usage: this.tierUsage(budgetTierKey({ kind: "person", personId: row.id }), nowMs),
      };
    });
  }

  async personLinks(personId: string): Promise<PersonLinkView[] | null> {
    if (!this.peopleRepo.get(personId)) return null;
    return this.admin.listLinks(personId).map((link) => ({ id: link.id, platform: link.platform, keyVersion: link.key_version, createdAt: link.created_at }));
  }

  async putPersonLimits(input: { nowMs: number; personId: string; patch: PersonLimitsPatch; reason: string }): Promise<AdminWriteResult> {
    return this.write((): AdminWriteResult => {
      const row = this.peopleRepo.get(input.personId);
      const before = this.config.getPerson(input.personId);
      if (!row || !before) return { ok: false, error: "person_not_found" };
      const { override, verified, displayName } = input.patch;
      if (override) {
        const issues = overrideIssues(override, input.personId);
        if (issues.length > 0) return { ok: false, error: "invalid_config", issues };
      }
      if (override !== undefined) this.config.putPersonOverride(input.personId, override, input.nowMs);
      if (verified !== undefined) this.admin.setVerified(input.personId, verified);
      if (displayName !== undefined) this.admin.setDisplayName(input.personId, displayName);
      const after = this.config.getPerson(input.personId);
      // 表示名は持ち主が付けた名前なので、 管理の記録には変えたかどうかだけを残す。
      this.log.append({
        at: input.nowMs, action: "person.limits", target: budgetTierKey({ kind: "person", personId: input.personId }),
        before: { verified: before.verified, override: before.override },
        after: { verified: after?.verified ?? null, override: after?.override ?? null, displayNameChanged: displayName !== undefined && displayName !== row.display_name },
        reason: input.reason,
      });
      return { ok: true };
    });
  }

  async addLink(input: { nowMs: number; personId: string; platform: RequesterPlatform; requesterId: string; reason: string }): Promise<AdminWriteResult<{ linkId: string }>> {
    if (!isValidRequesterId(input.platform, input.requesterId)) return { ok: false, error: "invalid_requester_id" };
    return this.write((): AdminWriteResult<{ linkId: string }> => {
      const person = this.peopleRepo.get(input.personId);
      if (!person) return { ok: false, error: "person_not_found" };
      const keyring = this.deps.keyring();
      const plan = planKeyVersions(this.keys.list(), keyring?.versions() ?? []);
      if (!keyring || plan.writeVersion === null || plan.missingVersions.length > 0) return { ok: false, error: "requester_key_unavailable" };
      const digests = plan.matchVersions.map((version) => keyring.digest(version, input.platform, input.requesterId));
      if (this.admin.findLinkInCompany(person.company_id, digests.map((digest) => digest.hmac))) return { ok: false, error: "already_linked" };
      const current = digests.find((digest) => digest.version === plan.writeVersion) ?? keyring.digest(plan.writeVersion, input.platform, input.requesterId);
      const linkId = this.newId();
      this.peopleRepo.addLink({ linkId, personId: input.personId, platform: input.platform, digest: current, nowMs: input.nowMs });
      this.log.append({
        at: input.nowMs, action: "person.link_add", target: budgetTierKey({ kind: "person", personId: input.personId }),
        before: null, after: { linkId, platform: input.platform, keyVersion: current.version }, reason: input.reason,
      });
      return { ok: true, linkId };
    });
  }

  async removeLink(input: { nowMs: number; personId: string; linkId: string; reason: string }): Promise<AdminWriteResult> {
    return this.write((): AdminWriteResult => {
      const link = this.admin.getLink(input.linkId);
      if (!link || link.person_id !== input.personId) return { ok: false, error: "link_not_found" };
      this.admin.deleteLink(link.id);
      this.log.append({
        at: input.nowMs, action: "person.link_remove", target: budgetTierKey({ kind: "person", personId: input.personId }),
        before: { linkId: link.id, platform: link.platform, keyVersion: link.key_version }, after: null, reason: input.reason,
      });
      return { ok: true };
    });
  }

  async splitLink(input: { nowMs: number; personId: string; linkId: string; reason: string }): Promise<AdminWriteResult<{ personId: string }>> {
    return this.write((): AdminWriteResult<{ personId: string }> => {
      const person = this.peopleRepo.get(input.personId);
      if (!person) return { ok: false, error: "person_not_found" };
      const link = this.admin.getLink(input.linkId);
      if (!link || link.person_id !== input.personId) return { ok: false, error: "link_not_found" };
      if (this.admin.listLinks(input.personId).length < 2) return { ok: false, error: "last_link" };
      // 分けた行は、 持ち主が確かめ直すまで新しい依頼者の低い既定で始める (使用の履歴は元の行に残す)。
      const newPersonId = this.newId();
      this.admin.createPerson({ personId: newPersonId, companyId: person.company_id, displayName: "", verified: false, nowMs: input.nowMs, dayKey: budgetPeriodKeys(input.nowMs).day });
      this.admin.moveLink(link.id, newPersonId, input.nowMs);
      this.log.append({
        at: input.nowMs, action: "person.split", target: `${budgetTierKey({ kind: "person", personId: input.personId })},${budgetTierKey({ kind: "person", personId: newPersonId })}`,
        before: { linkId: link.id }, after: { linkId: link.id }, reason: input.reason,
      });
      return { ok: true, personId: newPersonId };
    });
  }

  async merge(input: { nowMs: number; from: string; into: string; reason: string }): Promise<AdminWriteResult> {
    if (input.from === input.into) return { ok: false, error: "merge_same_person" };
    return this.write((): AdminWriteResult => {
      const from = this.peopleRepo.get(input.from);
      const into = this.peopleRepo.get(input.into);
      if (!from || !into) return { ok: false, error: "person_not_found" };
      // 依頼者の行は会社ごと (§5.2)。 会社をまたいでまとめると会社の段の数え方が崩れるので受けない。
      if (from.company_id !== into.company_id) return { ok: false, error: "merge_company_mismatch" };
      const fromTier = budgetTierKey({ kind: "person", personId: from.id });
      const intoTier = budgetTierKey({ kind: "person", personId: into.id });
      const moved = this.admin.moveLinks(from.id, into.id, input.nowMs);
      this.admin.retagSubjectTier(fromTier, intoTier);
      this.admin.mergeUsage(fromTier, intoTier, input.nowMs);
      this.admin.mergeLastUsed(from.id, into.id);
      if (!into.display_name && from.display_name) this.admin.setDisplayName(into.id, from.display_name);
      this.admin.deleteLimits(fromTier);
      this.admin.deletePerson(from.id);
      this.log.append({
        at: input.nowMs, action: "person.merge", target: `${intoTier},${fromTier}`,
        before: { fromVerified: from.verified === 1, intoVerified: into.verified === 1 }, after: { movedLinks: moved }, reason: input.reason,
      });
      return { ok: true };
    });
  }

  async ledger(input: { sinceMs: number | null; companyId: string | null; limit: number; offset: number }): Promise<Paged<LedgerView>> {
    const { rows, total } = this.admin.listLedger({
      ...input, companyTier: input.companyId === null ? null : budgetTierKey({ kind: "company", companyId: input.companyId }),
    });
    return { total, rows: rows.map(ledgerView) };
  }

  async refusals(input: { sinceMs: number | null; limit: number; offset: number }): Promise<Paged<RefusalView>> {
    const { rows, total } = this.admin.listRefusals(input);
    return {
      total,
      rows: rows.map((row) => ({
        id: row.id, reason: row.reason, stage: row.stage, tierKey: row.tier_key, companyId: row.company_id, sessionId: row.session_id,
        count: row.count, firstAt: row.first_at, lastAt: row.last_at,
      })),
    };
  }

  async adminLog(input: { limit: number; offset: number }): Promise<Paged<AdminLogView>> {
    const { rows, total } = this.log.list(input);
    const parse = (text: string | null): unknown => (text === null ? null : JSON.parse(text));
    return { total, rows: rows.map((row) => ({ id: row.id, at: row.at, action: row.action, target: row.target, before: parse(row.before_json), after: parse(row.after_json), reason: row.reason })) };
  }

  async stop(): Promise<{ stopped: boolean; reason: string; updatedAt: number | null }> {
    const row = this.db.prepare(`SELECT enabled, reason, updated_at FROM org_budget_switches WHERE name = 'stop'`).get() as
      | { enabled: number; reason: string; updated_at: number } | undefined;
    return { stopped: row?.enabled === 1, reason: row?.reason ?? "", updatedAt: row?.updated_at ?? null };
  }

  async putStop(input: { nowMs: number; stopped: boolean; reason: string }): Promise<AdminWriteResult> {
    return this.write((): AdminWriteResult => {
      const before = this.config.isStopped();
      this.config.setStopped(input.stopped, input.reason, input.nowMs);
      this.log.append({ at: input.nowMs, action: "stop.put", target: "stop", before: { stopped: before }, after: { stopped: input.stopped }, reason: input.reason });
      return { ok: true };
    });
  }

  async hmacKeys(): Promise<{ keys: HmacKeyView[]; writeVersion: number | null; missingVersions: number[] }> {
    const loaded = this.deps.keyring()?.versions() ?? [];
    const states = this.keys.list();
    const counts = new Map(this.peopleRepo.linkCountsByVersion().map((row) => [row.key_version, row.n]));
    const versions = [...new Set([...states.map((row) => row.version), ...loaded])].sort((a, b) => a - b);
    const plan = planKeyVersions(states, loaded);
    return {
      keys: versions.map((version) => ({
        version, state: states.find((row) => row.version === version)?.state ?? null, loaded: loaded.includes(version), linkCount: counts.get(version) ?? 0,
      })),
      writeVersion: plan.writeVersion,
      missingVersions: plan.missingVersions,
    };
  }

  async setHmacKeyState(input: { nowMs: number; version: number; state: HmacKeyState; reason: string; force: boolean }): Promise<AdminWriteResult> {
    return this.write((): AdminWriteResult => {
      const current = this.keys.list().find((row) => row.version === input.version)?.state ?? null;
      if (current === null) {
        // 版を足す: この管制に読み込まれた鍵だけを「有効」で足せる (鍵の値は Cc の外の秘密の置き場から env で渡す)。
        if (input.state !== "active") return { ok: false, error: "key_version_not_found" };
        if (!this.deps.keyring()?.has(input.version)) return { ok: false, error: "key_not_loaded" };
        this.keys.ensure(input.version, input.nowMs);
      } else {
        if (current === input.state) return { ok: true };
        if (!KEY_TRANSITIONS[current].includes(input.state)) return { ok: false, error: "invalid_key_transition" };
        if (input.state === "active" && !this.deps.keyring()?.has(input.version)) return { ok: false, error: "key_not_loaded" };
        // 廃止した版のひも付けは照合できなくなる (その人は新しい依頼者として数える。 §10.2)。 残っていれば、 持ち主が force で確かめたときだけ。
        const inUse = this.peopleRepo.linkCountsByVersion().find((row) => row.key_version === input.version)?.n ?? 0;
        if (input.state === "retired" && inUse > 0 && !input.force) return { ok: false, error: "key_version_in_use" };
        this.keys.setState(input.version, input.state, input.nowMs);
      }
      this.log.append({ at: input.nowMs, action: "hmac_key.state", target: `hmac_key:v${input.version}`, before: { state: current }, after: { state: input.state, force: input.force }, reason: input.reason });
      return { ok: true };
    });
  }
}

function ledgerView(row: OrgBudgetLedgerRow): LedgerView {
  return {
    id: row.id, at: row.at, sessionId: row.session_id, launchKind: row.launch_kind, vendor: row.vendor, model: row.model,
    companyTier: row.company_tier, subjectTier: row.subject_tier, inputTokens: row.input_tokens, outputTokens: row.output_tokens,
    cacheReadTokens: row.cache_read_tokens, cacheWriteTokens: row.cache_write_5m_tokens + row.cache_write_1h_tokens,
    webSearchRequests: row.web_search_requests, webFetchRequests: row.web_fetch_requests,
    microUsd: row.micro_usd, turns: row.turns, estimated: row.estimated === 1, priceVersion: row.price_version,
  };
}
