import { RuntimeSettingsStore, type LictorMode } from "./runtime-settings.js";
import { EncryptedSettingsStore, type SettingsStore } from "./settings-store.js";
import type { SecretBox } from "../shared/secret-box.js";
import { WorkflowSettingsStore, type WorkflowSettingsDefaults } from "./workflow-settings.js";
import { WorkspaceSettingsStore, type WorkspaceSettingsDefaults } from "./workspace-settings.js";
import { WorkflowToggles } from "../workflow/toggles.js";
import type { WorkflowKey } from "../workflow/keys.js";
import type { InstructionAgent } from "../agent-instructions/instruction-policy.js";

export type { LictorMode } from "./runtime-settings.js";

export interface AdminStateDefaults extends WorkspaceSettingsDefaults, WorkflowSettingsDefaults {
  lictorDevPath?: string;
  reaperSessionEndGraceSec?: number;
}

/** Compatibility facade; domain policy lives in the three focused stores. */
export class AdminState {
  readonly workspace: WorkspaceSettingsStore;
  readonly workflow: WorkflowSettingsStore;
  readonly runtime: RuntimeSettingsStore;
  /** ワークフロー個別有効化フラグ (DB → env → 既定 true)。 値は都度解決。 */
  readonly workflows: WorkflowToggles;
  /**
   * schema_meta の素の key/value 口。 設定レジストリ (config/settings) が
   * キー単位の汎用読み書きに使う。 意味付けは上の 3 ストアが持つ。
   */
  readonly store: SettingsStore;

  /**
   * `rawStore` は schema_meta の口 (プロセスで 1 つの `PortSettingsStore`)。 読み取りはその写しから返すので、
   * 起動の流れは `rawStore.ready` を待ってから使う (src/admin/settings-store.ts)。
   */
  constructor(rawStore: SettingsStore, defaults: AdminStateDefaults = {}, secretBox?: SecretBox, warn?: (message: string) => void) {
    const store: SettingsStore = secretBox ? new EncryptedSettingsStore(rawStore, secretBox, warn) : rawStore;
    this.store = store;
    this.workspace = new WorkspaceSettingsStore(store, defaults);
    this.workflow = new WorkflowSettingsStore(store, defaults);
    this.runtime = new RuntimeSettingsStore(store, defaults.lictorDevPath, defaults.reaperSessionEndGraceSec);
    this.workflows = new WorkflowToggles({ store });
  }

  isWorkflowEnabled(key: WorkflowKey): boolean { return this.workflows.isEnabled(key); }
  async setWorkflowEnabled(key: WorkflowKey, value: boolean): Promise<void> { await this.workflows.setEnabled(key, value); }

  getChatMuted(): boolean { return this.runtime.getChatMuted(); }
  async setChatMuted(value: boolean): Promise<void> { await this.runtime.setChatMuted(value); }
  getRulesEnabled(): boolean { return this.runtime.getRulesEnabled(); }
  async setRulesEnabled(value: boolean): Promise<void> { await this.runtime.setRulesEnabled(value); }
  getWorkspaceRoots(): string[] { return this.workspace.getRoots(); }
  getWorkspaceRoot(): string { return this.workspace.getPrimaryRoot(); }
  async setWorkspaceRoots(values: string[]): Promise<void> { await this.workspace.setRoots(values); }
  async setWorkspaceRoot(value: string): Promise<void> { await this.workspace.setPrimaryRoot(value); }
  getGithubOrg(): string { return this.workspace.getGithubOrg(); }
  async setGithubOrg(value: string): Promise<void> { await this.workspace.setGithubOrg(value); }
  getReactionWorkflowEnabled(): boolean { return this.workflow.getReactionEnabled(); }
  async setReactionWorkflowEnabled(value: boolean): Promise<void> { await this.workflow.setReactionEnabled(value); }
  // 発火ユーザの allowlist は撤去済み (社員名簿 staff_members が判定の正本)。
  getRevisorAutoSubmitEnabled(): boolean { return this.workflow.getRevisorAutoSubmitEnabled(); }
  async setRevisorAutoSubmitEnabled(value: boolean): Promise<void> { await this.workflow.setRevisorAutoSubmitEnabled(value); }
  getCcWorkflowEnabled(): boolean { return this.workflow.getCcEnabled(); }
  async setCcWorkflowEnabled(value: boolean): Promise<void> { await this.workflow.setCcEnabled(value); }
  getReactionEmojiOverrides(): Record<string, string> { return this.workflow.getEmojiOverrides(); }
  getReactionActionPolicies(): Record<string, { subsidiary?: boolean; capability?: string }> {
    return this.workflow.getActionPolicies();
  }
  async setReactionActionPolicy(
    action: string,
    patch: { subsidiary?: boolean | null; capability?: string | null },
  ): Promise<void> { await this.workflow.setActionPolicy(action, patch); }
  async setReactionEmojiOverride(emoji: string, action: string): Promise<void> { await this.workflow.setEmojiOverride(emoji, action); }
  async deleteReactionEmojiOverride(emoji: string): Promise<void> { await this.workflow.deleteEmojiOverride(emoji); }
  getLictorMode(): LictorMode { return this.runtime.getLictorMode(); }
  async setLictorMode(value: string): Promise<void> { await this.runtime.setLictorMode(value); }
  getLictorDevPath(): string { return this.runtime.getLictorDevPath(); }
  async setLictorDevPath(value: string): Promise<void> { await this.runtime.setLictorDevPath(value); }
  getLictorProdExe(): string { return this.runtime.getLictorProdExe(); }
  async setLictorProdExe(value: string): Promise<void> { await this.runtime.setLictorProdExe(value); }
  getDailyTokenBudget(): number { return this.runtime.getDailyTokenBudget(); }
  async setDailyTokenBudget(value: number): Promise<void> { await this.runtime.setDailyTokenBudget(value); }
  getDelegationIdentifiers(): { invoiceSkillCommand: string; partnerDisplayName: string } {
    return this.runtime.getDelegationIdentifiers();
  }
  getDelegationMaxConcurrency(): number { return this.runtime.getDelegationMaxConcurrency(); }
  async setDelegationMaxConcurrency(value: number): Promise<void> { await this.runtime.setDelegationMaxConcurrency(value); }
  getHarnessStrongImplModels(): string[] { return this.runtime.getHarnessStrongImplModels(); }
  async setHarnessStrongImplModels(models: string[]): Promise<void> { await this.runtime.setHarnessStrongImplModels(models); }
  getHarnessMainPushAllowlist(): string[] { return this.runtime.getHarnessMainPushAllowlist(); }
  getMentionUserId(): string | null { return this.runtime.getMentionUserId(); }
  async setMentionUserId(value: string | null): Promise<void> { await this.runtime.setMentionUserId(value); }
  getDelegationWatchdogEnabled(): boolean { return this.runtime.getDelegationWatchdogEnabled(); }
  async setDelegationWatchdogEnabled(value: boolean): Promise<void> { await this.runtime.setDelegationWatchdogEnabled(value); }
  getDelegationWatchdogIdleSec(): number { return this.runtime.getDelegationWatchdogIdleSec(); }
  async setDelegationWatchdogIdleSec(value: number): Promise<void> { await this.runtime.setDelegationWatchdogIdleSec(value); }
  getDelegationWatchdogMaxNudges(): number { return this.runtime.getDelegationWatchdogMaxNudges(); }
  async setDelegationWatchdogMaxNudges(value: number): Promise<void> { await this.runtime.setDelegationWatchdogMaxNudges(value); }
  getDelegationWatchdogUnstartedSec(): number { return this.runtime.getDelegationWatchdogUnstartedSec(); }
  async setDelegationWatchdogUnstartedSec(value: number): Promise<void> { await this.runtime.setDelegationWatchdogUnstartedSec(value); }
  getDelegationFinishedRunScanEnabled(): boolean { return this.runtime.getDelegationFinishedRunScanEnabled(); }
  getDelegationFinishedRunAutoReap(): boolean { return this.runtime.getDelegationFinishedRunAutoReap(); }
  getDelegationFinishedRunGraceSec(): number { return this.runtime.getDelegationFinishedRunGraceSec(); }
  getReaperSessionEndGraceSec(): number { return this.runtime.getReaperSessionEndGraceSec(); }
  async setReaperSessionEndGraceSec(value: number): Promise<void> { await this.runtime.setReaperSessionEndGraceSec(value); }
  getThinkingMessagesEnabled(): boolean { return this.runtime.getThinkingMessagesEnabled(); }
  async setThinkingMessagesEnabled(value: boolean): Promise<void> { await this.runtime.setThinkingMessagesEnabled(value); }
  getEnforceSessionSecret(): boolean { return this.runtime.getEnforceSessionSecret(); }
  async setEnforceSessionSecret(value: boolean): Promise<void> { await this.runtime.setEnforceSessionSecret(value); }
  getLanguageGuardEnabled(): boolean { return this.runtime.getLanguageGuardEnabled(); }
  getControlSessionEnabled(): boolean { return this.runtime.getControlSessionEnabled(); }
  getControlSessionReaperEnabled(): boolean { return this.runtime.getControlSessionReaperEnabled(); }
  getControlSessionBodyEnabled(): boolean { return this.runtime.getControlSessionBodyEnabled(); }
  getDeskEnabled(): boolean { return this.runtime.getDeskEnabled(); }
  getDeskDepartmentId(): string | null { return this.runtime.getDeskDepartmentId(); }
  getDotsCardTriageEnabled(): boolean { return this.runtime.getDotsCardTriageEnabled(); }
  getDotsSessionReportEnabled(): boolean { return this.runtime.getDotsSessionReportEnabled(); }
  getDotsSessionReportIntervalMinutes(): number { return this.runtime.getDotsSessionReportIntervalMinutes(); }
  getGoalStopQuestionGuardEnabled(): boolean { return this.runtime.getGoalStopQuestionGuardEnabled(); }
  getCronJobOverrides(): Record<string, string> { return this.runtime.getCronJobOverrides(); }
  getCronJobOverride(jobName: string): string | null { return this.runtime.getCronJobOverride(jobName); }
  async setCronJobOverride(jobName: string, callName: string | null): Promise<void> { await this.runtime.setCronJobOverride(jobName, callName); }
  getCronJobAgent(jobName: string): InstructionAgent | null { return this.runtime.getCronJobAgent(jobName); }
  async setCronJobAgent(jobName: string, agent: InstructionAgent | null): Promise<void> { await this.runtime.setCronJobAgent(jobName, agent); }
  getCronJobAgentFallbackMinutes(): number { return this.runtime.getCronJobAgentFallbackMinutes(); }
  async setCronJobAgentFallbackMinutes(minutes: number): Promise<void> { await this.runtime.setCronJobAgentFallbackMinutes(minutes); }
  async migrateCronJobOverride(oldJobName: string, newJobName: string, oldDefaultCallName: string, newDefaultCallName: string): Promise<void> {
    await this.runtime.migrateCronJobOverride(oldJobName, newJobName, oldDefaultCallName, newDefaultCallName);
  }

  snapshot() {
    return {
      chat_muted: this.getChatMuted(), rules_enabled: this.getRulesEnabled(),
      workspace_root: this.getWorkspaceRoot(), workspace_roots: this.getWorkspaceRoots(),
      github_org: this.getGithubOrg(), reaction_workflow_enabled: this.getReactionWorkflowEnabled(),
      cc_workflow_enabled: this.getCcWorkflowEnabled(),
      revisor_auto_submit_enabled: this.getRevisorAutoSubmitEnabled(),
      lictor_mode: this.getLictorMode(),
      lictor_dev_path: this.getLictorDevPath(), lictor_prod_exe: this.getLictorProdExe(),
      daily_token_budget: this.getDailyTokenBudget(), delegation_max_concurrency: this.getDelegationMaxConcurrency(),
      harness_strong_impl_models: this.getHarnessStrongImplModels(), mention_user_id: this.getMentionUserId(),
      harness_main_push_allowlist: this.getHarnessMainPushAllowlist(),
      cron_job_overrides: this.getCronJobOverrides(),
      delegation_watchdog_enabled: this.getDelegationWatchdogEnabled(),
      delegation_watchdog_idle_sec: this.getDelegationWatchdogIdleSec(),
      delegation_watchdog_max_nudges: this.getDelegationWatchdogMaxNudges(),
      delegation_watchdog_unstarted_sec: this.getDelegationWatchdogUnstartedSec(),
      reaper_session_end_grace_sec: this.getReaperSessionEndGraceSec(),
      delegation_finished_run_scan_enabled: this.getDelegationFinishedRunScanEnabled(),
      delegation_finished_run_auto_reap: this.getDelegationFinishedRunAutoReap(),
      delegation_finished_run_grace_sec: this.getDelegationFinishedRunGraceSec(),
      workflows: this.workflows.snapshot(),
    };
  }
}
