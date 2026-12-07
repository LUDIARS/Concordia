import { describe, it, expect } from "vitest";
import { loadConfig, isLoopbackHost } from "../src/shared/config.js";

describe("loadConfig spawnDefaultCwd resolution", () => {
  it("env CONCORDIA_SPAWN_DEFAULT_CWD が最優先", () => {
    const cfg = loadConfig({
      CONCORDIA_SPAWN_DEFAULT_CWD: "D:\\custom\\path",
      LUDIARS_ROOT: "D:\\LUDIARS",
    } as NodeJS.ProcessEnv);
    expect(cfg.spawnDefaultCwd).toBe("D:\\custom\\path");
  });

  it("env の前後 whitespace は trim される", () => {
    const cfg = loadConfig({
      CONCORDIA_SPAWN_DEFAULT_CWD: "  D:\\custom\\path  ",
    } as NodeJS.ProcessEnv);
    expect(cfg.spawnDefaultCwd).toBe("D:\\custom\\path");
  });

  it("CONCORDIA_SPAWN_DEFAULT_CWD 未設定なら LUDIARS_ROOT を spawn cwd に使わない", () => {
    const cfg = loadConfig({ LUDIARS_ROOT: "D:\\LUDIARS" } as NodeJS.ProcessEnv);
    expect(cfg.spawnDefaultCwd).toBe("");
  });

  it("LUDIARS_ROOT は workspaceRoot として前後 whitespace を trim する", () => {
    const cfg = loadConfig({ LUDIARS_ROOT: "  E:/Document/Ars  " } as NodeJS.ProcessEnv);
    expect(cfg.spawnDefaultCwd).toBe("");
    expect(cfg.workspaceRoot).toBe("E:/Document/Ars");
  });

  it("どちらの env も無ければ空 (ドライブを焼き込まない)", () => {
    const cfg = loadConfig({} as NodeJS.ProcessEnv);
    expect(cfg.spawnDefaultCwd).toBe("");
  });

  it("env が空文字でも LUDIARS_ROOT にフォールバックしない", () => {
    const cfg = loadConfig({
      CONCORDIA_SPAWN_DEFAULT_CWD: "",
      LUDIARS_ROOT: "D:\\LUDIARS",
    } as NodeJS.ProcessEnv);
    expect(cfg.spawnDefaultCwd).toBe("");
  });

  it("workspaceRoot は CONCORDIA_WORKSPACE_ROOT > spawnDefaultCwd(=LUDIARS_ROOT)", () => {
    expect(loadConfig({ LUDIARS_ROOT: "D:\\LUDIARS" } as NodeJS.ProcessEnv).workspaceRoot).toBe("D:\\LUDIARS");
    expect(
      loadConfig({ LUDIARS_ROOT: "D:\\LUDIARS", CONCORDIA_WORKSPACE_ROOT: "D:\\OTHER" } as NodeJS.ProcessEnv).workspaceRoot,
    ).toBe("D:\\OTHER");
  });

  it("LUDIARS_ROOT があれば githubOrg は LUDIARS、 無ければ空", () => {
    expect(loadConfig({ LUDIARS_ROOT: "D:\\LUDIARS" } as NodeJS.ProcessEnv).githubOrg).toBe("LUDIARS");
    expect(loadConfig({} as NodeJS.ProcessEnv).githubOrg).toBe("");
  });
});

describe("loadConfig reaper lost grace", () => {
  it("defaults to five minutes", () => {
    expect(loadConfig({} as NodeJS.ProcessEnv).reaperLostGraceSec).toBe(300);
  });

  it("reads CONCORDIA_REAPER_LOST_GRACE_SEC", () => {
    expect(loadConfig({ CONCORDIA_REAPER_LOST_GRACE_SEC: "900" } as NodeJS.ProcessEnv).reaperLostGraceSec).toBe(900);
  });
});

describe("loadConfig delegation watchdog interval", () => {
  it("uses the default interval for invalid values", () => {
    expect(loadConfig({ CONCORDIA_DELEGATION_WATCHDOG_INTERVAL_MS: "Infinity" } as NodeJS.ProcessEnv).delegationWatchdogIntervalMs).toBe(1_800_000);
    expect(loadConfig({ CONCORDIA_DELEGATION_WATCHDOG_INTERVAL_MS: "0" } as NodeJS.ProcessEnv).delegationWatchdogIntervalMs).toBe(1_800_000);
  });
});

describe("isLoopbackHost", () => {
  it("loopback とみなすもの", () => {
    for (const h of ["", "127.0.0.1", "127.1.2.3", "::1", "[::1]", "localhost", "LOCALHOST", "  127.0.0.1  "]) {
      expect(isLoopbackHost(h)).toBe(true);
    }
  });

  it("非 loopback とみなすもの", () => {
    for (const h of ["0.0.0.0", "::", "192.168.1.10", "10.0.0.5", "example.com", "0.0.0.0:11111"]) {
      expect(isLoopbackHost(h)).toBe(false);
    }
  });
});

describe("loadConfig session event retention", () => {
  it("defaults to 30 days and accepts a positive integer", () => {
    expect(loadConfig({}).purgeAfterDays).toBe(30);
    expect(loadConfig({ CONCORDIA_PURGE_AFTER_DAYS: " 14 " }).purgeAfterDays).toBe(14);
  });

  it("rejects NaN, zero, negative and fractional values instead of silently using them", () => {
    for (const raw of ["abc", "0", "-1", "1.5", "30d"]) {
      expect(() => loadConfig({ CONCORDIA_PURGE_AFTER_DAYS: raw })).toThrow(/CONCORDIA_PURGE_AFTER_DAYS/);
    }
  });
});

describe("loadConfig stallNudgeEnabled (spec/feature/personal-contract-auto-stop.md)", () => {
  it("停滞時の注入は既定 OFF、env=1 のときだけ ON", () => {
    expect(loadConfig({}).stallNudgeEnabled).toBe(false);
    expect(loadConfig({ CONCORDIA_STALL_NUDGE_ENABLED: "1" }).stallNudgeEnabled).toBe(true);
    expect(loadConfig({ CONCORDIA_STALL_NUDGE_ENABLED: "0" }).stallNudgeEnabled).toBe(false);
  });
});
