import { personalContractStoppedFlag } from "../personal-contract/launch-origin.js";
import {
  DEFAULT_MAIN_PUSH_ALLOWLIST,
  MAIN_PUSH_ALLOWLIST_ENV,
  parseMainPushAllowlist,
} from "../harness/main-push-allowlist.js";
import { DEFAULT_UNSTARTED_SEC } from "../delegation/unstarted-run.js";
import { DEFAULT_ZOMBIE_GRACE_MS } from "../delegation/zombie-run-detect.js";
import type { InstructionAgent } from "../agent-instructions/instruction-policy.js";
import { DEFAULT_AGENT_FALLBACK_MINUTES, parseAgentChoice } from "../scheduler/agent-dispatch-policy.js";
import type { SettingsStore } from "./settings-store.js";

const KEYS = {
  chatMuted: "admin.chat_muted", rulesEnabled: "admin.rules_enabled",
  lictorMode: "admin.lictor_mode", lictorDev: "admin.lictor_dev_path", lictorProd: "admin.lictor_prod_exe",
  dailyBudget: "admin.daily_token_budget", delegationMax: "admin.delegation_max_concurrency",
  strongModels: "harness.strong_impl_models", mentionUser: "admin.mention_user_id",
  mainPushAllowlist: "harness.main_push_allowlist",
  cronJobOverrides: "admin.cron_job_overrides",
  invoiceSkillCommand: "delegation.invoice_skill_command",
  partnerDisplayName: "delegation.partner_display_name",
  watchdogEnabled: "admin.delegation_watchdog_enabled",
  watchdogIdleSec: "admin.delegation_watchdog_idle_sec",
  watchdogMaxNudges: "admin.delegation_watchdog_max_nudges",
  watchdogUnstartedSec: "admin.delegation_watchdog_unstarted_sec",
  reaperSessionEndGraceSec: "admin.reaper_session_end_grace_sec",
  finishedRunScanEnabled: "admin.delegation_finished_run_scan_enabled",
  finishedRunAutoReap: "admin.delegation_finished_run_auto_reap",
  finishedRunGraceSec: "admin.delegation_finished_run_grace_sec",
  thinkingMessages: "admin.thinking_messages_enabled",
  enforceSessionSecret: "admin.enforce_session_secret",
  languageGuard: "admin.language_guard_enabled",
  goalStopQuestionGuard: "admin.goal_stop_question_guard_enabled",
  controlSession: "admin.control_session_enabled",
  controlSessionReaper: "admin.control_session_reaper_enabled",
  controlSessionBody: "admin.control_session_body_enabled",
  deskEnabled: "admin.desk_enabled",
  deskDepartment: "admin.desk_department_id",
  dotsCardTriage: "admin.control_cards_dots_triage_enabled",
  dotsSessionReport: "admin.control_session_dots_report_enabled",
  dotsSessionReportIntervalMinutes: "admin.control_session_dots_report_interval_minutes",
  cronJobAgentPrefix: "scheduler.cron_job_agent.",
  cronJobAgentFallbackMinutes: "scheduler.cron_job_agent_fallback_minutes",
} as const;

export type LictorMode = "auto" | "dev" | "prod";

export class RuntimeSettingsStore {
  constructor(
    private readonly store: SettingsStore,
    private readonly lictorDevDefault = "",
    private readonly reaperSessionEndGraceDefault = 300,
  ) {}
  getChatMuted(): boolean { return this.store.getBoolean(KEYS.chatMuted, true); }
  async setChatMuted(value: boolean): Promise<void> { await this.store.setBoolean(KEYS.chatMuted, value); }
  getRulesEnabled(): boolean { return this.store.getBoolean(KEYS.rulesEnabled, false); }
  async setRulesEnabled(value: boolean): Promise<void> { await this.store.setBoolean(KEYS.rulesEnabled, value); }
  getLictorMode(): LictorMode {
    const value = this.store.get(KEYS.lictorMode);
    return value === "dev" || value === "prod" ? value : "auto";
  }
  async setLictorMode(value: string): Promise<void> {
    if (value !== "auto" && value !== "dev" && value !== "prod") throw new Error("lictor_mode must be one of auto / dev / prod");
    await this.store.set(KEYS.lictorMode, value);
  }
  getLictorDevPath(): string { return this.store.get(KEYS.lictorDev)?.trim() || this.lictorDevDefault; }
  async setLictorDevPath(value: string): Promise<void> { await this.store.set(KEYS.lictorDev, value.trim()); }
  getLictorProdExe(): string { return this.store.get(KEYS.lictorProd) ?? ""; }
  async setLictorProdExe(value: string): Promise<void> { await this.store.set(KEYS.lictorProd, value.trim()); }
  getDailyTokenBudget(): number { return positiveOrZero(this.store.get(KEYS.dailyBudget), 0); }
  async setDailyTokenBudget(value: number): Promise<void> { await this.store.set(KEYS.dailyBudget, String(requireNonNegative(value, "daily_token_budget"))); }
  /**
   * 取引先ごとに違う識別子。 このリポジトリは public なので既定は空で、
   * 実際の値は各インストールの DB にだけ置く
   * (spec/plan/2026-09-04-externalize-partner-identifiers.md)。
   */
  getDelegationIdentifiers(): { invoiceSkillCommand: string; partnerDisplayName: string } {
    return {
      invoiceSkillCommand: this.store.get(KEYS.invoiceSkillCommand)?.trim() ?? "",
      partnerDisplayName: this.store.get(KEYS.partnerDisplayName)?.trim() ?? "",
    };
  }
  getDelegationMaxConcurrency(): number { return positiveOrZero(this.store.get(KEYS.delegationMax), 4); }
  async setDelegationMaxConcurrency(value: number): Promise<void> { await this.store.set(KEYS.delegationMax, String(requireNonNegative(value, "delegation_max_concurrency"))); }
  getHarnessStrongImplModels(): string[] {
    try {
      const parsed = JSON.parse(this.store.get(KEYS.strongModels) ?? "[]") as unknown;
      if (Array.isArray(parsed) && parsed.length > 0) return parsed.filter((item): item is string => typeof item === "string" && !!item.trim());
    } catch { /* use defaults */ }
    return ["fable", "sol-ultra"];
  }
  async setHarnessStrongImplModels(models: string[]): Promise<void> { await this.store.set(KEYS.strongModels, JSON.stringify(models.map((model) => model.trim()).filter(Boolean))); }
  /**
   * main 直 push を許可するリポ。 解決順は 設定 (WebUI) → env
   * {@link MAIN_PUSH_ALLOWLIST_ENV} → 既定シード。 設定に空配列を保存した場合は
   * 「例外なし」の明示指定として尊重する (env / 既定へフォールバックしない)。
   */
  getHarnessMainPushAllowlist(): string[] {
    const raw = this.store.get(KEYS.mainPushAllowlist);
    if (raw !== null) {
      try {
        const parsed = JSON.parse(raw) as unknown;
        if (!Array.isArray(parsed) || parsed.some((item) => typeof item !== "string")) return [];
        return parsed.map((item) => item.trim()).filter(Boolean);
      } catch {
        // 明示設定の破損時に既定例外を有効化しない (fail-closed)。
        return [];
      }
    }
    return parseMainPushAllowlist(process.env[MAIN_PUSH_ALLOWLIST_ENV]) ?? [...DEFAULT_MAIN_PUSH_ALLOWLIST];
  }
  getMentionUserId(): string | null { return this.store.get(KEYS.mentionUser)?.trim() || null; }
  async setMentionUserId(value: string | null): Promise<void> { await this.store.set(KEYS.mentionUser, value?.trim() ?? ""); }
  // 委託 run watchdog (spec/tasks/2026-08-08-delegation-run-watchdog.md)。
  getDelegationWatchdogEnabled(): boolean { return this.store.getBoolean(KEYS.watchdogEnabled, true); }
  async setDelegationWatchdogEnabled(value: boolean): Promise<void> { await this.store.setBoolean(KEYS.watchdogEnabled, value); }
  getDelegationWatchdogIdleSec(): number { return positiveOrDefault(this.store.get(KEYS.watchdogIdleSec), 1800); }
  async setDelegationWatchdogIdleSec(value: number): Promise<void> { await this.store.set(KEYS.watchdogIdleSec, String(requirePositive(value, "delegation_watchdog_idle_sec"))); }
  getDelegationWatchdogMaxNudges(): number { return positiveOrDefault(this.store.get(KEYS.watchdogMaxNudges), 3); }
  async setDelegationWatchdogMaxNudges(value: number): Promise<void> { await this.store.set(KEYS.watchdogMaxNudges, String(requirePositive(value, "delegation_watchdog_max_nudges"))); }
  /** 委託プロンプト未達 (transcript 0 行) とみなすまでの秒数。 idle 判定とは別軸で短い。 */
  getDelegationWatchdogUnstartedSec(): number { return positiveOrDefault(this.store.get(KEYS.watchdogUnstartedSec), DEFAULT_UNSTARTED_SEC); }
  async setDelegationWatchdogUnstartedSec(value: number): Promise<void> { await this.store.set(KEYS.watchdogUnstartedSec, String(requirePositive(value, "delegation_watchdog_unstarted_sec"))); }
  /**
   * 終了済み run のプロセス残留 (ゾンビ) 走査。 検出は既定 ON、 kill は既定 OFF。
   * kill は共有インフラの lifecycle 操作なので、 明示的に有効化したときだけ行う。
  */
  getDelegationFinishedRunScanEnabled(): boolean { return this.store.getBoolean(KEYS.finishedRunScanEnabled, true); }
  getDelegationFinishedRunAutoReap(): boolean { return this.store.getBoolean(KEYS.finishedRunAutoReap, false); }
  getDelegationFinishedRunGraceSec(): number {
    return positiveOrDefault(this.store.get(KEYS.finishedRunGraceSec), DEFAULT_ZOMBIE_GRACE_MS / 1000);
  }
  getReaperSessionEndGraceSec(): number { return positiveOrDefault(this.store.get(KEYS.reaperSessionEndGraceSec), this.reaperSessionEndGraceDefault); }
  async setReaperSessionEndGraceSec(value: number): Promise<void> { await this.store.set(KEYS.reaperSessionEndGraceSec, String(requirePositive(value, "reaper_session_end_grace_sec"))); }
  /**
   * assistant の thinking を session_messages に流すか (既定 OFF — 2026-08-12 neco 指示:
   * 中継面に thinking が出るのは不要なことが多い)。 解決順は DB (WebUI 設定) → env → 既定。
   */
  getThinkingMessagesEnabled(): boolean {
    const raw = this.store.get(KEYS.thinkingMessages);
    if (raw !== null && raw.trim() !== "") return raw === "1" || raw === "true";
    const env = process.env.CONCORDIA_THINKING_MESSAGES_ENABLED?.trim();
    if (env !== undefined && env !== "") return env === "1" || env === "true";
    return false;
  }
  async setThinkingMessagesEnabled(value: boolean): Promise<void> { await this.store.setBoolean(KEYS.thinkingMessages, value); }

  /**
   * セッションごとの秘密 (`x-concordia-session-secret`) と本人の印 (`launch_origin="self"`) を
   * 強制検証するか (既定 OFF)。解決順は DB (WebUI 設定) → env → 既定 false。
   */
  getEnforceSessionSecret(): boolean {
    const raw = this.store.get(KEYS.enforceSessionSecret);
    if (raw !== null && raw.trim() !== "") return raw === "1" || raw === "true";
    const env = process.env.CONCORDIA_ENFORCE_SESSION_SECRET?.trim();
    if (env !== undefined && env !== "") return env === "1" || env === "true";
    return false;
  }
  async setEnforceSessionSecret(value: boolean): Promise<void> { await this.store.setBoolean(KEYS.enforceSessionSecret, value); }

  /**
   * 英語化したセッションへ日本語の補正を inject するか (既定 ON — 2026-10-01 neco 指示)。
   * 解決順は DB (WebUI 設定) → 既定。
   */
  getLanguageGuardEnabled(): boolean {
    const raw = this.store.get(KEYS.languageGuard);
    if (raw !== null && raw.trim() !== "") return raw === "1" || raw === "true";
    return true;
  }

  /**
   * ゴールを止めるだけの質問に Cc が「推奨案で進めて」と答えるか。解決順は DB (WebUI 設定) → 既定。
   * 既定 OFF: Genius の自動回答は無人の入力で、別アカウントのセッションにだけ渡す
   * (設計 v0.4 §5.1、spec/feature/personal-contract-auto-stop.md。旧既定 ON は 2026-11-12 neco 指示)。
   */
  getGoalStopQuestionGuardEnabled(): boolean {
    const raw = this.store.get(KEYS.goalStopQuestionGuard);
    const stored = raw !== null && raw.trim() !== "" ? raw === "1" || raw === "true" : false;
    // 個人契約では無人の回答を渡さない。DB に ON が残っていても実効値は OFF (personal-contract-auto-stop.md)。
    return personalContractStoppedFlag(stored);
  }

  /**
   * 管制セッションを動かすか (既定 OFF — 2026-11-16 neco 指示、人間の決定待ち)。
   * 解決順は DB (WebUI 設定) → 既定。巡回ごとに読むので切替に再起動は要らない。
   */
  getControlSessionEnabled(): boolean {
    const raw = this.store.get(KEYS.controlSession);
    if (raw !== null && raw.trim() !== "") return raw === "1" || raw === "true";
    return false;
  }

  /**
   * 管制の子セッションの片付けを動かすか (既定 ON — 2026-11-16 neco 指示)。管制セッション自体が OFF なら動かない。
   * 解決順は DB (WebUI 設定) → 既定。巡回ごとに読むので切替に再起動は要らない。
   */
  getControlSessionReaperEnabled(): boolean {
    const raw = this.store.get(KEYS.controlSessionReaper);
    if (raw !== null && raw.trim() !== "") return raw === "1" || raw === "true";
    return true;
  }

  /** Cc 内の管制セッション本体を起動するか (Cc v5 は既定 OFF、spec/feature/control-session.md §1)。 */
  getControlSessionBodyEnabled(): boolean { return this.flag(KEYS.controlSessionBody, false); }
  /** 依頼窓口の新規受付 (既定 ON、spec/feature/request-desk.md)。 */
  /** 既定 OFF: 依頼窓口からの起動は他人起点で、別アカウントへ移すまで止める (spec/feature/personal-contract-auto-stop.md)。 */
  /** 依頼窓口からの起動は他人起点。DB に ON が残っていても実効値は OFF (personal-contract-auto-stop.md)。 */
  getDeskEnabled(): boolean { return personalContractStoppedFlag(this.flag(KEYS.deskEnabled, false)); }
  /** 依頼から起動するセッションの部署。空は部署なし。 */
  getDeskDepartmentId(): string | null { return this.store.get(KEYS.deskDepartment)?.trim() || null; }
  /** 管制カードの捌きを dots に頼むか (既定 ON、spec/feature/control-cards.md)。 */
  getDotsCardTriageEnabled(): boolean { return this.flag(KEYS.dotsCardTriage, true); }
  getDotsSessionReportEnabled(): boolean { return this.flag(KEYS.dotsSessionReport, true); }
  /** 範囲 (10〜1440) の確認は dots-session-report.ts の normalizeReportInterval が行う。 */
  getDotsSessionReportIntervalMinutes(): number { return positiveOrDefault(this.store.get(KEYS.dotsSessionReportIntervalMinutes), 60); }

  /** DB (WebUI 設定) → 既定。巡回ごとに読むので切替に再起動は要らない。 */
  private flag(key: string, fallback: boolean): boolean {
    const raw = this.store.get(key);
    if (raw !== null && raw.trim() !== "") return raw === "1" || raw === "true";
    return fallback;
  }

  /**
   * 内部 cron (src/scheduler/cron-jobs.ts) の call_name を、コード再デプロイなしで
   * WebUI から切り替えるための override。 job_name → call_name の map。
   * 未設定/null 相当のキーは削除し、cron-jobs.ts の既定 call_name を使わせる。
   */
  getCronJobOverrides(): Record<string, string> {
    return parseCronJobOverrides(this.store.get(KEYS.cronJobOverrides));
  }
  getCronJobOverride(jobName: string): string | null {
    return this.getCronJobOverrides()[jobName] ?? null;
  }
  /** 読んで書き戻すので、 書き込みのトランザクションで DB の値を読み直して書く (別のプロセスの書き込みを消さない)。 */
  async setCronJobOverride(jobName: string, callName: string | null): Promise<void> {
    await this.store.transaction(async (tx) => {
      const overrides = parseCronJobOverrides(await tx.get(KEYS.cronJobOverrides));
      if (callName === null || !callName.trim()) delete overrides[jobName];
      else overrides[jobName] = callName.trim();
      await tx.set(KEYS.cronJobOverrides, JSON.stringify(overrides));
    });
  }

  /**
   * 定時ジョブの宛先 (spec/feature/parttimer-agent-dispatch.md)。 "" / 未設定 = 従来の委託、
   * "dots" / "muse" = 外部エージェントへの指令。 許可リスト外の保存値は従来の委託として扱う。
   * data builder の有無の判定は API 層 (保存時に 400) が持つ。
   */
  getCronJobAgent(jobName: string): InstructionAgent | null {
    const parsed = parseAgentChoice(this.store.get(`${KEYS.cronJobAgentPrefix}${jobName}`));
    return parsed.ok ? parsed.agent : null;
  }
  async setCronJobAgent(jobName: string, agent: InstructionAgent | null): Promise<void> {
    const key = `${KEYS.cronJobAgentPrefix}${jobName}`;
    if (agent === null) await this.store.delete(key);
    else await this.store.set(key, agent);
  }
  /** 受け取られない指令を委託へ戻すまでの分 (既定 180)。 */
  getCronJobAgentFallbackMinutes(): number {
    return positiveOrDefault(this.store.get(KEYS.cronJobAgentFallbackMinutes), DEFAULT_AGENT_FALLBACK_MINUTES);
  }
  async setCronJobAgentFallbackMinutes(minutes: number): Promise<void> {
    if (!Number.isInteger(minutes) || minutes < 1 || minutes > 7 * 24 * 60) throw new Error("fallback_minutes must be an integer between 1 and 10080");
    await this.store.set(KEYS.cronJobAgentFallbackMinutes, String(minutes));
  }

  /**
   * Renames a cron job's persisted override without discarding an administrator's
   * explicit template choice. If the old override selected the retired default,
   * use the new default instead.
   */
  async migrateCronJobOverride(oldJobName: string, newJobName: string, oldDefaultCallName: string, newDefaultCallName: string): Promise<void> {
    await this.store.transaction(async (tx) => {
      const overrides = parseCronJobOverrides(await tx.get(KEYS.cronJobOverrides));
      const oldCallName = overrides[oldJobName];
      if (!oldCallName) return;

      if (!overrides[newJobName]) {
        overrides[newJobName] = oldCallName === oldDefaultCallName ? newDefaultCallName : oldCallName;
      }
      delete overrides[oldJobName];
      await tx.set(KEYS.cronJobOverrides, JSON.stringify(overrides));
    });
  }
}

function parseCronJobOverrides(raw: string | null): Record<string, string> {
  try {
    const parsed = JSON.parse(raw ?? "{}") as unknown;
    if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
      const out: Record<string, string> = {};
      for (const [jobName, callName] of Object.entries(parsed as Record<string, unknown>)) {
        if (typeof callName === "string" && callName.trim()) out[jobName] = callName.trim();
      }
      return out;
    }
  } catch { /* treat as unset */ }
  return {};
}

function positiveOrZero(raw: string | null, fallback: number): number {
  if (raw === null) return fallback;
  const value = Number(raw);
  return Number.isFinite(value) && value > 0 ? Math.floor(value) : 0;
}
function requireNonNegative(value: number, field: string): number {
  if (!Number.isFinite(value)) throw new Error(`${field} must be a finite number`);
  return Math.max(0, Math.floor(value));
}
function positiveOrDefault(raw: string | null, fallback: number): number {
  if (raw === null) return fallback;
  const value = Number(raw);
  return Number.isFinite(value) && value > 0 ? Math.floor(value) : fallback;
}
function requirePositive(value: number, field: string): number {
  if (!Number.isFinite(value) || value <= 0) throw new Error(`${field} must be a positive number`);
  return Math.floor(value);
}
