import { describe, it, expect, beforeEach, afterEach } from "vitest";
import { DEFAULT_MAIN_PUSH_ALLOWLIST, MAIN_PUSH_ALLOWLIST_ENV } from "../harness/main-push-allowlist.js";
import { RuntimeSettingsStore } from "./runtime-settings.js";
import { getSetting } from "../config/settings/registry.js";
import { MemorySettingsStore, type SettingsStore } from "./settings-store.js";

/** in-memory な SettingsStore (DB 不要 — 解決順だけを検証する)。 */
function makeStore(): SettingsStore {
  return new MemorySettingsStore();
}

describe("RuntimeSettingsStore.getHarnessMainPushAllowlist", () => {
  const original = process.env[MAIN_PUSH_ALLOWLIST_ENV];
  let store: SettingsStore;
  let settings: RuntimeSettingsStore;

  beforeEach(() => {
    delete process.env[MAIN_PUSH_ALLOWLIST_ENV];
    store = makeStore();
    settings = new RuntimeSettingsStore(store);
  });
  afterEach(() => {
    if (original === undefined) delete process.env[MAIN_PUSH_ALLOWLIST_ENV];
    else process.env[MAIN_PUSH_ALLOWLIST_ENV] = original;
  });

  it("未設定なら既定シード (PartnerOrg ローカルクローン)", () => {
    expect(settings.getHarnessMainPushAllowlist()).toEqual([...DEFAULT_MAIN_PUSH_ALLOWLIST]);
  });

  it("env を既定より優先する", () => {
    process.env[MAIN_PUSH_ALLOWLIST_ENV] = "Foo, Bar";
    expect(settings.getHarnessMainPushAllowlist()).toEqual(["Foo", "Bar"]);
  });

  it("設定値を env より優先する", async () => {
    process.env[MAIN_PUSH_ALLOWLIST_ENV] = "Foo";
    await store.set("harness.main_push_allowlist", JSON.stringify([" Baz "]));
    expect(settings.getHarnessMainPushAllowlist()).toEqual(["Baz"]);
  });

  it("空配列の保存は「例外なし」の明示指定として尊重する", async () => {
    process.env[MAIN_PUSH_ALLOWLIST_ENV] = "Foo";
    await store.set("harness.main_push_allowlist", "[]");
    expect(settings.getHarnessMainPushAllowlist()).toEqual([]);
  });

  it("明示設定が壊れていたら env / 既定へ戻さず fail-closed にする", async () => {
    process.env[MAIN_PUSH_ALLOWLIST_ENV] = "Foo";
    await store.set("harness.main_push_allowlist", "not-json");
    expect(settings.getHarnessMainPushAllowlist()).toEqual([]);

    await store.set("harness.main_push_allowlist", JSON.stringify({ repo: "Foo" }));
    expect(settings.getHarnessMainPushAllowlist()).toEqual([]);
  });
});

describe("RuntimeSettingsStore.getControlSessionEnabled", () => {
  it("未設定なら OFF (人間の決定待ち)、WebUI で保存した値を優先する (spec/feature/control-session.md §6)", async () => {
    const store = makeStore();
    const settings = new RuntimeSettingsStore(store);
    expect(settings.getControlSessionEnabled()).toBe(false);
    await store.setBoolean("admin.control_session_enabled", true);
    expect(settings.getControlSessionEnabled()).toBe(true);
    await store.set("admin.control_session_enabled", "0");
    expect(settings.getControlSessionEnabled()).toBe(false);
  });
});

describe("RuntimeSettingsStore.getControlSessionReaperEnabled", () => {
  it("未設定なら ON、WebUI で保存した値を優先する (spec/feature/control-session.md §9)", async () => {
    const store = makeStore();
    const settings = new RuntimeSettingsStore(store);
    expect(settings.getControlSessionReaperEnabled()).toBe(true);
    await store.set("admin.control_session_reaper_enabled", "0");
    expect(settings.getControlSessionReaperEnabled()).toBe(false);
    await store.setBoolean("admin.control_session_reaper_enabled", true);
    expect(settings.getControlSessionReaperEnabled()).toBe(true);
  });
});

describe("RuntimeSettingsStore.getLanguageGuardEnabled", () => {
  it("未設定なら ON、WebUI で保存した値を優先する", async () => {
    const store = makeStore();
    const settings = new RuntimeSettingsStore(store);
    expect(settings.getLanguageGuardEnabled()).toBe(true);
    await store.setBoolean("admin.language_guard_enabled", false);
    expect(settings.getLanguageGuardEnabled()).toBe(false);
    await store.set("admin.language_guard_enabled", "true");
    expect(settings.getLanguageGuardEnabled()).toBe(true);
  });
});

describe("RuntimeSettingsStore の dots への定期報告 (spec/feature/control-session.md §14)", () => {
  it("未設定なら ON で 60 分、WebUI で保存した値を優先する", async () => {
    const store = makeStore();
    const settings = new RuntimeSettingsStore(store);
    expect(settings.getDotsSessionReportEnabled()).toBe(true);
    expect(settings.getDotsSessionReportIntervalMinutes()).toBe(60);
    await store.setBoolean("admin.control_session_dots_report_enabled", false);
    await store.set("admin.control_session_dots_report_interval_minutes", "30");
    expect(settings.getDotsSessionReportEnabled()).toBe(false);
    expect(settings.getDotsSessionReportIntervalMinutes()).toBe(30);
  });
});

describe("RuntimeSettingsStore の無人処理の既定 (spec/feature/personal-contract-auto-stop.md)", () => {
  it("Genius の自動回答と依頼窓口は既定 OFF。DB に ON が残っていても、別アカウントの経路ができるまで実効値は OFF", async () => {
    const store = makeStore();
    const settings = new RuntimeSettingsStore(store);
    expect(settings.getGoalStopQuestionGuardEnabled()).toBe(false);
    expect(settings.getDeskEnabled()).toBe(false);
    await store.set("admin.goal_stop_question_guard_enabled", "1");
    await store.setBoolean("admin.desk_enabled", true);
    expect(settings.getGoalStopQuestionGuardEnabled()).toBe(false);
    expect(settings.getDeskEnabled()).toBe(false);
  });
});

describe("設定画面の実効値 (spec/feature/personal-contract-auto-stop.md)", () => {
  const db = (meta: Record<string, string>) => ({
    readMeta: (key: string) => meta[key] ?? null,
    readDiscord: () => null,
    readSlack: () => null,
    readRevisor: () => null,
    readGithub: () => null,
  });

  it("DB に ON が残っていても、依頼窓口と Genius の自動回答は実効値 OFF を表示し、保存値と理由を添える", () => {
    const stored = db({ "admin.desk_enabled": "1", "admin.goal_stop_question_guard_enabled": "1" });
    for (const key of ["desk.enabled", "session.goal_stop_question_guard_enabled"]) {
      const resolved = getSetting(key, stored, {});
      expect(resolved?.value).toBe(false);
      expect(resolved?.storedValue).toBe(true);
      expect(resolved?.effectiveNote).toMatch(/別アカウント/);
      expect(resolved).not.toHaveProperty("effectiveOverride");
    }
  });
});
