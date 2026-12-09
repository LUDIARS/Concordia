import { describe, it, expect, beforeEach, vi } from "vitest";
import { randomBytes } from "node:crypto";
import { makeTestDb, refreshTestConfig, testSettingsStore } from "./helpers/db.js";
import { AdminState } from "../src/admin/state.js";
import { SecretBox, isEncrypted } from "../src/shared/secret-box.js";
import { DEFAULT_MAIN_PUSH_ALLOWLIST } from "../src/harness/main-push-allowlist.js";
import { WORKFLOW_KEYS, workflowDefaultEnabled } from "../src/workflow/keys.js";

async function boot() {
  const db = makeTestDb();
  return { db, state: new AdminState(await testSettingsStore(db)) };
}

describe("AdminState", () => {
  let env: Awaited<ReturnType<typeof boot>>;
  beforeEach(async () => { env = await boot(); });

  it("chat_muted defaults to true (safer-by-default)", async () => {
    expect(env.state.getChatMuted()).toBe(true);
  });

  it("rules_enabled defaults to false (kills claude calls on a fresh DB)", async () => {
    expect(env.state.getRulesEnabled()).toBe(false);
  });

  it("setChatMuted / getChatMuted round-trip", async () => {
    await env.state.setChatMuted(false);
    expect(env.state.getChatMuted()).toBe(false);
    await env.state.setChatMuted(true);
    expect(env.state.getChatMuted()).toBe(true);
  });

  it("setRulesEnabled persists across new AdminState instances", async () => {
    await env.state.setRulesEnabled(true);
    const second = new AdminState(await testSettingsStore(env.db));
    expect(second.getRulesEnabled()).toBe(true);
  });

  it("snapshot returns the full settings set", async () => {
    await env.state.setChatMuted(false);
    await env.state.setRulesEnabled(true);
    expect(env.state.snapshot()).toEqual({
      chat_muted: false,
      rules_enabled: true,
      workspace_root: "",
      workspace_roots: [],
      github_org: "",
      reaction_workflow_enabled: false,
      cc_workflow_enabled: false,
      revisor_auto_submit_enabled: true,
      lictor_mode: "auto",
      lictor_dev_path: "",
      lictor_prod_exe: "",
      daily_token_budget: 0,
      delegation_max_concurrency: 4,
      harness_strong_impl_models: ["fable", "sol-ultra"],
      mention_user_id: null,
      // main 直 push 許可リスト (PartnerOrg 例外)。 設定 / env 未指定なので既定シード。
      harness_main_push_allowlist: [...DEFAULT_MAIN_PUSH_ALLOWLIST],
      cron_job_overrides: {},
      delegation_watchdog_enabled: true,
      delegation_watchdog_idle_sec: 1800,
      delegation_watchdog_max_nudges: 3,
      delegation_watchdog_unstarted_sec: 300,
      reaper_session_end_grace_sec: 300,
      delegation_finished_run_scan_enabled: true,
      delegation_finished_run_auto_reap: false,
      delegation_finished_run_grace_sec: 600,
      // ワークフロー個別有効化フラグ。 GitHub は外部入力を受けるため既定 OFF。
      // 一覧を手で写すと key を足すたびにここが落ちるだけなので、 正本から導く。
      // 一覧と既定値の対応はキー定義から導く。
      workflows: Object.fromEntries(
        WORKFLOW_KEYS.map((key) => [key, { enabled: workflowDefaultEnabled(key), source: "default" }]),
      ),
    });
  });

  it("daily_token_budget: 既定 0 / set-get / 負値は 0 / 非有限は throw", async () => {
    expect(env.state.getDailyTokenBudget()).toBe(0);
    await env.state.setDailyTokenBudget(500_000);
    expect(env.state.getDailyTokenBudget()).toBe(500_000);
    expect(new AdminState(await testSettingsStore(env.db)).getDailyTokenBudget()).toBe(500_000); // 永続
    await env.state.setDailyTokenBudget(-10);
    expect(env.state.getDailyTokenBudget()).toBe(0);
    await expect(env.state.setDailyTokenBudget(Infinity)).rejects.toThrow();
  });

  // spec/feature/parttimer-agent-dispatch.md: 定時ジョブの宛先は既定で従来の委託、 戻しの分は既定 180。
  it("cron job agent: 既定は委託 (null) / dots を永続 / null で既定へ戻す / 戻しの分は既定 180", async () => {
    expect(env.state.getCronJobAgent("deps-sweep-daily")).toBeNull();
    await env.state.setCronJobAgent("deps-sweep-daily", "dots");
    expect(new AdminState(await testSettingsStore(env.db)).getCronJobAgent("deps-sweep-daily")).toBe("dots");
    await env.state.setCronJobAgent("deps-sweep-daily", null);
    expect(env.state.getCronJobAgent("deps-sweep-daily")).toBeNull();
    expect(env.state.getCronJobAgentFallbackMinutes()).toBe(180);
    await env.state.setCronJobAgentFallbackMinutes(30);
    expect(new AdminState(await testSettingsStore(env.db)).getCronJobAgentFallbackMinutes()).toBe(30);
    await expect(env.state.setCronJobAgentFallbackMinutes(0)).rejects.toThrow();
  });

  it("migrates a renamed cron job override without losing a custom template", async () => {
    await env.state.setCronJobOverride("ludiars-review-daily", "custom-review-template");

    await env.state.migrateCronJobOverride(
      "ludiars-review-daily",
      "ludiars-review-weekly",
      "ludiars-review-daily",
      "ludiars-review-weekly",
    );

    expect(env.state.getCronJobOverride("ludiars-review-daily")).toBeNull();
    expect(env.state.getCronJobOverride("ludiars-review-weekly")).toBe("custom-review-template");
  });

  it("replaces a retired cron default while migrating its override", async () => {
    await env.state.setCronJobOverride("ludiars-review-daily", "ludiars-review-daily");

    await env.state.migrateCronJobOverride(
      "ludiars-review-daily",
      "ludiars-review-weekly",
      "ludiars-review-daily",
      "ludiars-review-weekly",
    );

    expect(env.state.getCronJobOverride("ludiars-review-daily")).toBeNull();
    expect(env.state.getCronJobOverride("ludiars-review-weekly")).toBe("ludiars-review-weekly");
  });

  it("keeps an existing override for the renamed cron job", async () => {
    await env.state.setCronJobOverride("ludiars-review-daily", "stale-custom-template");
    await env.state.setCronJobOverride("ludiars-review-weekly", "current-custom-template");

    await env.state.migrateCronJobOverride(
      "ludiars-review-daily",
      "ludiars-review-weekly",
      "ludiars-review-daily",
      "ludiars-review-weekly",
    );

    expect(env.state.getCronJobOverride("ludiars-review-daily")).toBeNull();
    expect(env.state.getCronJobOverride("ludiars-review-weekly")).toBe("current-custom-template");
  });

  it("workspace roots: multi set / get + primary + dedupe + legacy fallback", async () => {
    // 既定 (config) フォールバック。
    const withDefaults = new AdminState(await testSettingsStore(env.db), { workspaceRoots: ["E:\\Document\\Ars", "D:\\Other"] });
    expect(withDefaults.getWorkspaceRoots()).toEqual(["E:\\Document\\Ars", "D:\\Other"]);
    expect(withDefaults.getWorkspaceRoot()).toBe("E:\\Document\\Ars");

    // 複数設定 + 重複/空除去 (正規化パスで dedup)。
    await env.state.setWorkspaceRoots(["E:\\A", "  ", "E:/A/", "F:\\B"]);
    expect(env.state.getWorkspaceRoots()).toEqual(["E:\\A", "F:\\B"]);
    expect(env.state.getWorkspaceRoot()).toBe("E:\\A");
    // 別インスタンスでも永続値が読める。
    expect(new AdminState(await testSettingsStore(env.db)).getWorkspaceRoots()).toEqual(["E:\\A", "F:\\B"]);

    // 単一 setter は配列キーを [value] に上書き。
    await env.state.setWorkspaceRoot("G:\\Solo");
    expect(env.state.getWorkspaceRoots()).toEqual(["G:\\Solo"]);
  });

  it("workspace roots: legacy single key migrates to list", async () => {
    // 旧 UI が書いた single key だけがある DB をシミュレート。
    env.db.prepare(`INSERT OR REPLACE INTO schema_meta(key, value) VALUES (?, ?)`).run(
      "admin.workspace_root",
      "E:\\Legacy",
    );
    expect(new AdminState(await testSettingsStore(env.db)).getWorkspaceRoots()).toEqual(["E:\\Legacy"]);
  });

  it("reaction_workflow_enabled defaults from constructor + round-trips", async () => {
    expect(env.state.getReactionWorkflowEnabled()).toBe(false);
    const withDefault = new AdminState(await testSettingsStore(env.db), { reactionWorkflowEnabled: true });
    expect(withDefault.getReactionWorkflowEnabled()).toBe(true);
    await withDefault.setReactionWorkflowEnabled(false);
    expect(new AdminState(await testSettingsStore(env.db), { reactionWorkflowEnabled: true }).getReactionWorkflowEnabled()).toBe(false);
  });

  // 発火ユーザの allowlist は AdminState から撤去済み (社員名簿 staff_members が正本)。
  // 権限判定の回帰テストは tests/staff-api.test.ts と src/staff/roles.test.ts が担う。

  it("cc_workflow_enabled defaults from constructor + round-trips", async () => {
    expect(env.state.getCcWorkflowEnabled()).toBe(false);
    const withDefault = new AdminState(await testSettingsStore(env.db), { ccWorkflowEnabled: true });
    expect(withDefault.getCcWorkflowEnabled()).toBe(true);
    await withDefault.setCcWorkflowEnabled(false);
    expect(new AdminState(await testSettingsStore(env.db), { ccWorkflowEnabled: true }).getCcWorkflowEnabled()).toBe(false);
  });

  // 既定 ON。 レビュー発火が黙って無くなる状態を作らないため、 明示 OFF だけが止める。
  it("revisor_auto_submit_enabled defaults to on + round-trips", async () => {
    expect(env.state.getRevisorAutoSubmitEnabled()).toBe(true);
    await env.state.setRevisorAutoSubmitEnabled(false);
    expect(new AdminState(await testSettingsStore(env.db)).getRevisorAutoSubmitEnabled()).toBe(false);
    await env.state.setRevisorAutoSubmitEnabled(true);
    expect(new AdminState(await testSettingsStore(env.db), { revisorAutoSubmitEnabled: false }).getRevisorAutoSubmitEnabled()).toBe(true);
  });

  it("reaction emoji overrides upsert / delete / persist", async () => {
    await env.state.setReactionEmojiOverride("🔥", "start-impl");
    await env.state.setReactionEmojiOverride("🧊", "memoria-note");
    expect(new AdminState(await testSettingsStore(env.db)).getReactionEmojiOverrides()).toEqual({ "🔥": "start-impl", "🧊": "memoria-note" });
    await env.state.deleteReactionEmojiOverride("🔥");
    expect(env.state.getReactionEmojiOverrides()).toEqual({ "🧊": "memoria-note" });
  });

  it("lictor mode validates + dev path falls back to default", async () => {
    const s = new AdminState(await testSettingsStore(env.db), { lictorDevPath: "E:\\Document\\Ars\\Lictor" });
    expect(s.getLictorMode()).toBe("auto");
    expect(s.getLictorDevPath()).toBe("E:\\Document\\Ars\\Lictor");
    await s.setLictorMode("prod");
    await s.setLictorProdExe(" C:\\lictor.exe ");
    expect(new AdminState(await testSettingsStore(env.db), { lictorDevPath: "x" }).getLictorMode()).toBe("prod");
    expect(s.getLictorProdExe()).toBe("C:\\lictor.exe");
    await expect(s.setLictorMode("bogus")).rejects.toThrow();
  });

  it("corrupt schema_meta value falls back to default", async () => {
    env.db
      .prepare(`INSERT OR REPLACE INTO schema_meta(key, value) VALUES (?, ?)`)
      .run("admin.daily_token_budget", "not-a-number");
    await refreshTestConfig(env.db);
    expect(env.state.getDailyTokenBudget()).toBe(0);
  });

  it("encrypts persisted user settings and migrates legacy plaintext", async () => {
    const box = new SecretBox(randomBytes(32));
    const encrypted = new AdminState(await testSettingsStore(env.db), {}, box);
    await encrypted.setDailyTokenBudget(50_000);
    const raw = env.db.prepare(`SELECT value FROM schema_meta WHERE key = ?`).get("admin.daily_token_budget") as { value: string };
    expect(isEncrypted(raw.value)).toBe(true);
    expect(raw.value).not.toContain("50000");
    expect(new AdminState(await testSettingsStore(env.db), {}, box).getDailyTokenBudget()).toBe(50_000);

    env.db.prepare(`INSERT OR REPLACE INTO schema_meta(key, value) VALUES (?, ?)`).run("admin.reaper_session_end_grace_sec", "180");
    await refreshTestConfig(env.db);
    expect(encrypted.getReaperSessionEndGraceSec()).toBe(180);
    // 平文の値は読んだ後に (読み出しを待たせずに) 暗号化して書き戻す。
    await vi.waitFor(() => {
      const migrated = env.db.prepare(`SELECT value FROM schema_meta WHERE key = ?`).get("admin.reaper_session_end_grace_sec") as { value: string };
      expect(isEncrypted(migrated.value)).toBe(true);
    });
  });

  it("session-end reaper grace defaults, persists, and rejects invalid values", async () => {
    expect(env.state.getReaperSessionEndGraceSec()).toBe(300);
    expect(new AdminState(await testSettingsStore(env.db), { reaperSessionEndGraceSec: 240 }).getReaperSessionEndGraceSec()).toBe(240);
    await env.state.setReaperSessionEndGraceSec(180);
    expect(new AdminState(await testSettingsStore(env.db)).getReaperSessionEndGraceSec()).toBe(180);
    await expect(env.state.setReaperSessionEndGraceSec(0)).rejects.toThrow();
  });

  it("delegation watchdog unstarted threshold persists and rejects invalid values", async () => {
    expect(env.state.getDelegationWatchdogUnstartedSec()).toBe(300);
    await env.state.setDelegationWatchdogUnstartedSec(120);
    expect(new AdminState(await testSettingsStore(env.db)).getDelegationWatchdogUnstartedSec()).toBe(120);
    await expect(env.state.setDelegationWatchdogUnstartedSec(0)).rejects.toThrow();
  });

  it("workspace_root / github_org fall back to constructor defaults when unset", async () => {
    const withDefaults = new AdminState(await testSettingsStore(env.db), {
      workspaceRoot: "E:\\Document\\Ars",
      githubOrg: "LUDIARS",
    });
    expect(withDefaults.getWorkspaceRoot()).toBe("E:\\Document\\Ars");
    expect(withDefaults.getGithubOrg()).toBe("LUDIARS");
  });

  it("setWorkspaceRoot / setGithubOrg override defaults and persist (trimmed)", async () => {
    const withDefaults = new AdminState(await testSettingsStore(env.db), {
      workspaceRoot: "E:\\Document\\Ars",
      githubOrg: "LUDIARS",
    });
    await withDefaults.setWorkspaceRoot("  D:\\work  ");
    await withDefaults.setGithubOrg(" ACME ");
    const second = new AdminState(await testSettingsStore(env.db), { workspaceRoot: "E:\\Document\\Ars", githubOrg: "LUDIARS" });
    expect(second.getWorkspaceRoot()).toBe("D:\\work");
    expect(second.getGithubOrg()).toBe("ACME");
  });

  it("blank workspace_root / github_org revert to defaults", async () => {
    const withDefaults = new AdminState(await testSettingsStore(env.db), { workspaceRoot: "E:\\Document\\Ars", githubOrg: "LUDIARS" });
    await withDefaults.setWorkspaceRoot("D:\\work");
    await withDefaults.setWorkspaceRoot("   ");
    expect(withDefaults.getWorkspaceRoot()).toBe("E:\\Document\\Ars");
  });
});
