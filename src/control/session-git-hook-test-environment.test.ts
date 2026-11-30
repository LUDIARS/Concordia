import { describe, expect, it } from "vitest";
import { applySessionGitHooks } from "./session-git-hooks.js";
import { sessionGitHookTestEnvironmentPatch } from "./session-git-hook-test-environment.js";

const gitSettings = [
  ["safe.directory", "/repo"],
  ["core.hooksPath", "/other-hooks"],
  ["credential.helper", ""],
] as const;

function restoreTestEnvironment(source: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const restored = { ...source };
  for (const [name, value] of Object.entries(sessionGitHookTestEnvironmentPatch(source))) {
    if (value === undefined) delete restored[name];
    else restored[name] = value;
  }
  return restored;
}

describe("sessionGitHookTestEnvironmentPatch", () => {
  it("runs after the worker setup has handled any inherited Cc slot", () => {
    expect(process.env.CONCORDIA_SESSION_HOOK_CONFIG_INDEX).toBeUndefined();
  });

  it.each([0, 1, gitSettings.length])("restores ordered Git settings with Cc at slot %i", (index) => {
    const env: NodeJS.ProcessEnv = { GIT_CONFIG_COUNT: "0", GIT_CONFIG_GLOBAL: "/config", OTHER: "retained" };
    const expected = { ...env, GIT_CONFIG_COUNT: String(gitSettings.length) };
    gitSettings.forEach(([key, value], slot) => {
      Object.assign(expected, { [`GIT_CONFIG_KEY_${slot}`]: key, [`GIT_CONFIG_VALUE_${slot}`]: value });
    });
    for (const [key, value] of gitSettings.slice(0, index)) {
      const slot = Number(env.GIT_CONFIG_COUNT);
      env[`GIT_CONFIG_KEY_${slot}`] = key;
      env[`GIT_CONFIG_VALUE_${slot}`] = value;
      env.GIT_CONFIG_COUNT = String(slot + 1);
    }
    applySessionGitHooks(env, "/cc-hooks");
    gitSettings.slice(index).forEach(([key, value], offset) => {
      const slot = index + 1 + offset;
      env[`GIT_CONFIG_KEY_${slot}`] = key;
      env[`GIT_CONFIG_VALUE_${slot}`] = value;
    });
    env.GIT_CONFIG_COUNT = String(gitSettings.length + 1);
    env.CONCORDIA_SESSION_HOOK_DEPTH = "1";
    const original = { ...env };

    expect(restoreTestEnvironment(env)).toEqual(expected);
    expect(env).toEqual(original);
    expect(sessionGitHookTestEnvironmentPatch(expected)).toEqual({});
  });

  it("restores an empty Git configuration when Cc installed the only slot", () => {
    const env = {};
    applySessionGitHooks(env, "/cc-hooks");
    expect(restoreTestEnvironment(env)).toEqual({ GIT_CONFIG_COUNT: "0" });
  });

  it("leaves the environment alone when there is no ownership marker", () => {
    expect(sessionGitHookTestEnvironmentPatch({
      CONCORDIA_SESSION_HOOK_DEPTH: "1",
      GIT_CONFIG_COUNT: "1",
      GIT_CONFIG_KEY_0: "core.hooksPath",
      GIT_CONFIG_VALUE_0: "/other-hooks",
    })).toEqual({});
  });

  it.each([
    { CONCORDIA_SESSION_HOOK_CONFIG_INDEX: "" },
    { CONCORDIA_SESSION_HOOK_CONFIG_INDEX: "-1" },
    { CONCORDIA_SESSION_HOOK_CONFIG_INDEX: "0x0" },
    { CONCORDIA_SESSION_HOOK_CONFIG_INDEX: "0.5" },
    { CONCORDIA_SESSION_HOOK_CONFIG_INDEX: "1" },
    { GIT_CONFIG_COUNT: undefined },
    { GIT_CONFIG_COUNT: "9007199254740992" },
    { GIT_CONFIG_COUNT: "2" },
    { GIT_CONFIG_KEY_0: "safe.directory" },
    { GIT_CONFIG_VALUE_0: undefined },
  ])("rejects inconsistent slots before changing the environment: %j", (override) => {
    const env = {};
    applySessionGitHooks(env, "/cc-hooks");
    const source = { ...env, ...override };
    const original = { ...source };
    expect(() => sessionGitHookTestEnvironmentPatch(source)).toThrow(/Git (hook )?configuration/);
    expect(source).toEqual(original);
  });
});
