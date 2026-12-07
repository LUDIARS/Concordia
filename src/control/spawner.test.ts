import { describe, it, expect, beforeEach, afterEach } from "vitest";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { spawnSession, type SpawnRequest } from "./spawner.js";
import {
  buildHeadlessCmdArgs,
  buildDirectSpawnCommand,
  buildMacTerminalShellCommand,
  buildMacTerminalSpawnArgs,
  buildSpawnEnvDelta,
  buildSatellesArgs,
  buildSpawnIdentityEnv,
  escapeCmdArg,
  escapePosixArg,
  CONCORDIA_SPAWN_CWD_MODE_ENV,
  CONCORDIA_SPAWN_ID_ENV,
  currentSatellesCodexRuntime,
  currentMacSpawnMode,
  currentSatellesLauncher,
  currentSatellesWslCodexBinary,
  currentSatellesWslDistro,
  currentSatellesWslUser,
  HEADLESS_SPAWN_PROVIDERS,
  isInteractiveSpawnPlatformSupported,
  LICTOR_CODEX_SANDBOX_ENV,
  resolveSpawnCwd,
  resolveAgentHomeCwd,
  resolveCastraDefaultCwd,
  sanitizeSpawnEnv,
  buildSessionSpawnEnvironment,
  SPAWN_PROVIDERS,
  validateProjectCwd,
} from "./spawner.js";

describe("macOS Terminal.app spawn builders", () => {
  it("quotes POSIX arguments including empty and single-quote values", async () => {
    expect(escapePosixArg("")).toBe("''");
    expect(escapePosixArg("a'b")).toBe("'a'\\''b'");
  });
  it("defaults to Terminal and rejects an invalid mode", async () => {
    expect(currentMacSpawnMode({})).toBe("terminal");
    expect(currentMacSpawnMode({ CONCORDIA_MAC_SPAWN: "direct" })).toBe("direct");
    expect(() => currentMacSpawnMode({ CONCORDIA_MAC_SPAWN: "other" })).toThrow("CONCORDIA_MAC_SPAWN");
  });
  it("builds only the explicit Terminal environment delta", async () => {
    const delta = buildSpawnEnvDelta({ origin: "self", provider: "codex", cwd: "/tmp/repo", env: { LICTOR_X: "yes", NOPE: "no", CONCORDIA_REVISOR_TOKEN: "secret" } }, "spawn-1");
    expect(delta).toMatchObject({ LICTOR_X: "yes", CONCORDIA_SPAWN_ID: "spawn-1", CONCORDIA_SPAWN_CWD_MODE: "provided" });
    expect(delta).not.toHaveProperty("NOPE");
    expect(delta).not.toHaveProperty("CONCORDIA_REVISOR_TOKEN");
  });
  it("composes title, cwd, environment and launcher", async () => {
    const command = buildMacTerminalShellCommand({ origin: "self", provider: "codex", title: "Work", cwd: "/tmp/repo", args: ["--model", "x"] }, ["node", "/tool/lictor.mjs"], { LICTOR_X: "yes" });
    expect(command).toContain("printf '\\033]0;%s\\007' 'Work'");
    expect(command).toContain("cd '/tmp/repo'");
    expect(command).toContain("env LICTOR_X='yes' 'node' '/tool/lictor.mjs' 'codex' '--model' 'x'");
    expect(() => buildMacTerminalShellCommand({ origin: "self", provider: "codex", args: ["bad\narg"] })).toThrow("unsafe");
    expect(() => buildMacTerminalShellCommand({ origin: "self", provider: "codex", title: "bad\u001b]52;c;payload\u0007" })).toThrow("control character");
    expect(() => buildMacTerminalShellCommand({ origin: "self", provider: "codex" }, ["lictor"], { "BAD-KEY": "x" })).toThrow("environment key");
  });
  it("passes a fixed AppleScript and shell command as argv", async () => {
    expect(buildMacTerminalSpawnArgs("echo ok")).toEqual(["-e", "on run argv", "-e", "tell application \"Terminal\" to do script (item 1 of argv)", "-e", "tell application \"Terminal\" to activate", "-e", "end run", "echo ok"]);
  });
});

describe("resolveSpawnCwd", () => {
  let dir: string;
  beforeEach(() => { dir = mkdtempSync(join(tmpdir(), "spawncwd-")); });
  afterEach(() => { try { rmSync(dir, { recursive: true, force: true }); } catch { /* ignore */ } });

  it("requested の実在文字列をそのまま採用", async () => {
    expect(await resolveSpawnCwd(dir, undefined)).toBe(dir);
  });

  it("未展開の ${var} は無効扱い → defaultCwd (実在) へフォールバック", async () => {
    // テンプレ default_cwd の展開漏れで "${target_repo}" が来ても wt に渡さない。
    expect(await resolveSpawnCwd("${target_repo}", dir)).toBe(dir);
  });

  it("${var} で defaultCwd も無ければ undefined", async () => {
    expect(await resolveSpawnCwd("${target_repo}", undefined)).toBeUndefined();
    expect(await resolveSpawnCwd("C:\\repo\\${name}", "")).toBeUndefined();
  });

  it("空/非文字列 requested は defaultCwd へ", async () => {
    expect(await resolveSpawnCwd("", dir)).toBe(dir);
    expect(await resolveSpawnCwd(undefined, dir)).toBe(dir);
    expect(await resolveSpawnCwd(null, dir)).toBe(dir);
  });

  it("defaultCwd が実在しなければ undefined", async () => {
    expect(await resolveSpawnCwd(undefined, join(dir, "does-not-exist"))).toBeUndefined();
  });
});

describe("project cwd three-out guard", () => {
  it("does not infer Castra from a workspace root", async () => {
    expect(resolveCastraDefaultCwd("E:/Document/Ars", {})).toBe("");
    expect(await resolveAgentHomeCwd("codex", undefined, "E:/Document/Ars")).toBeUndefined();
  });

  it("rejects only an omitted cwd; workspace root (Castra) is an allowed Session cwd", async () => {
    expect(validateProjectCwd(undefined, ["E:/Document/Ars"])).toContain("project cwd is required");
    // Castra (workspace root) itself is intentionally allowed as a Session cwd —
    // destructive git ops against it are guarded separately (session-work-policy.ts),
    // not by rejecting the cwd choice here.
    expect(validateProjectCwd("E:\\Document\\Ars", ["E:/Document/Ars"])).toBeNull();
    expect(validateProjectCwd("E:/Document/Ars/Concordia", ["E:/Document/Ars"])).toBeNull();
  });
});

describe("sanitizeSpawnEnv (CWE-78 env 注入対策)", () => {
  it("allowlist prefix と Claude thinking の専用 key だけ通す", async () => {
    expect(sanitizeSpawnEnv({ LICTOR_LOCAL_MODEL: "gemma4:12b" })).toEqual({
      LICTOR_LOCAL_MODEL: "gemma4:12b",
    });
    expect(sanitizeSpawnEnv({ CONCORDIA_FOO: "x" })).toEqual({ CONCORDIA_FOO: "x" });
    expect(sanitizeSpawnEnv({ CLAUDE_CODE_DISABLE_THINKING: "1" })).toEqual({
      CLAUDE_CODE_DISABLE_THINKING: "1",
    });
  });

  it("危険な loader/実行系 env は全て捨てる", async () => {
    expect(
      sanitizeSpawnEnv({
        NODE_OPTIONS: "--require=/tmp/evil.js",
        LD_PRELOAD: "/tmp/evil.so",
        PATH: "/tmp/evil",
        ELECTRON_RUN_AS_NODE: "1",
        DYLD_INSERT_LIBRARIES: "/tmp/evil.dylib",
      }),
    ).toEqual({});
  });

  it("allowlist key と危険 key の混在 → allowlist のみ残る", async () => {
    expect(
      sanitizeSpawnEnv({ LICTOR_LOCAL_MODEL: "m", NODE_OPTIONS: "--require=x" }),
    ).toEqual({ LICTOR_LOCAL_MODEL: "m" });
  });

  it("undefined / 非文字列値は空または無視", async () => {
    expect(sanitizeSpawnEnv(undefined)).toEqual({});
    expect(sanitizeSpawnEnv({ LICTOR_X: 1 as unknown as string })).toEqual({});
  });
});

describe("buildSessionSpawnEnvironment", () => {
  it("never passes Revisor service credentials to an interactive session", async () => {
    const inherited = {
      CONCORDIA_REVISOR_WORKFLOW_TOKEN: "workflow-secret",
      CONCORDIA_REVISOR_TOKEN: "trigger-secret",
      concordia_revisor_workflow_token: "differently-cased-workflow-secret",
      concordia_revisor_token: "differently-cased-trigger-secret",
      KEEP: "yes",
    };
    const environment = buildSessionSpawnEnvironment(
      {
        origin: "self",
        provider: "codex",
        env: {
          CONCORDIA_REVISOR_WORKFLOW_TOKEN: "explicit-workflow-secret",
          CONCORDIA_REVISOR_TOKEN: "explicit-trigger-secret",
        },
      },
      inherited,
      "spawn-1",
    );

    expect(environment).toEqual(expect.objectContaining({
      KEEP: "yes",
      CONCORDIA_SPAWN_ID: "spawn-1",
    }));
    expect(environment).not.toHaveProperty("CONCORDIA_REVISOR_WORKFLOW_TOKEN");
    expect(environment).not.toHaveProperty("CONCORDIA_REVISOR_TOKEN");
    expect(environment).not.toHaveProperty("concordia_revisor_workflow_token");
    expect(environment).not.toHaveProperty("concordia_revisor_token");
  });

  it("codex-sdk + runtime既定(native): SATELLES_* を一切注入しない (完全後方互換)", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex-sdk" },
      { KEEP: "yes" } as unknown as NodeJS.ProcessEnv,
      "spawn-native",
    );
    expect(environment).not.toHaveProperty("SATELLES_CODEX_RUNTIME");
    expect(environment).not.toHaveProperty("SATELLES_WSL_DISTRO");
    expect(environment).not.toHaveProperty("SATELLES_WSL_USER");
    expect(environment).not.toHaveProperty("SATELLES_WSL_CODEX_BINARY");
  });

  it("codex-sdk: operator の sandbox 制約を継承し、request からの権限上書きを拒否する", async () => {
    const environment = buildSessionSpawnEnvironment(
      {
        origin: "self",
        provider: "codex-sdk",
        env: { SATELLES_CODEX_SANDBOX: "danger-full-access" },
      },
      { SATELLES_CODEX_SANDBOX: "workspace-write" } as unknown as NodeJS.ProcessEnv,
      "spawn-sandboxed",
    );
    expect(environment.SATELLES_CODEX_SANDBOX).toBe("workspace-write");
  });

  it("codex-sdk + native delegation: operator の danger-full-access を許可する", async () => {
    const environment = buildSessionSpawnEnvironment(
      {
        provider: "codex-sdk",
        origin: "self",
        env: { CONCORDIA_DELEGATION_RUN_ID: "run-1" },
      },
      {
        CONCORDIA_SATELLES_CODEX_RUNTIME: "native",
        SATELLES_CODEX_SANDBOX: "danger-full-access",
      } as unknown as NodeJS.ProcessEnv,
      "run-1",
    );
    expect(environment.SATELLES_CODEX_SANDBOX).toBe("danger-full-access");
  });

  it("持ち主本人の操作でない委託 run には danger-full-access を渡さない (spec/feature/personal-contract-auto-stop.md)", () => {
    for (const origin of ["self-automation", "other"] as const) {
      const environment = buildSessionSpawnEnvironment(
        { provider: "codex-sdk", origin, env: { CONCORDIA_DELEGATION_RUN_ID: "run-1" } },
        { CONCORDIA_SATELLES_CODEX_RUNTIME: "native", SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
        "run-1",
      );
      expect(environment.SATELLES_CODEX_SANDBOX).toBe("workspace-write");
    }
  });

  it("codex-sdk: delegation run id と spawn id が違う場合は workspace-write に下げる", async () => {
    const environment = buildSessionSpawnEnvironment(
      {
        origin: "self",
        provider: "codex-sdk",
        env: { CONCORDIA_DELEGATION_RUN_ID: "run-1" },
      },
      { SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
      "another-spawn",
    );
    expect(environment.SATELLES_CODEX_SANDBOX).toBe("workspace-write");
  });

  it("codex-sdk: delegation marker がない danger-full-access は workspace-write に下げる", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex-sdk" },
      { SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
      "spawn-native-ad-hoc",
    );
    expect(environment.SATELLES_CODEX_SANDBOX).toBe("workspace-write");
  });

  it("codex-sdk + native forum session: 内部フラグがあれば danger-full-access を許可する", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex-sdk", forumSessionHostAccess: true },
      {
        CONCORDIA_SATELLES_CODEX_RUNTIME: "native",
        SATELLES_CODEX_SANDBOX: "danger-full-access",
      } as unknown as NodeJS.ProcessEnv,
      "spawn-forum-1",
    );
    expect(environment.SATELLES_CODEX_SANDBOX).toBe("danger-full-access");
  });

  it("codex-sdk + runtime=wsl: forum session でも danger-full-access は workspace-write に下げる", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex-sdk", forumSessionHostAccess: true },
      {
        CONCORDIA_SATELLES_CODEX_RUNTIME: "wsl",
        SATELLES_CODEX_SANDBOX: "danger-full-access",
      } as unknown as NodeJS.ProcessEnv,
      "spawn-forum-wsl",
    );
    expect(environment.SATELLES_CODEX_SANDBOX).toBe("workspace-write");
  });

  it("codex-sdk + runtime=wsl: delegation でも danger-full-access は workspace-write に下げる", async () => {
    const environment = buildSessionSpawnEnvironment(
      {
        origin: "self",
        provider: "codex-sdk",
        env: { CONCORDIA_DELEGATION_RUN_ID: "run-1" },
      },
      {
        CONCORDIA_SATELLES_CODEX_RUNTIME: "wsl",
        SATELLES_CODEX_SANDBOX: "danger-full-access",
      } as unknown as NodeJS.ProcessEnv,
      "spawn-wsl-delegation",
    );
    expect(environment.SATELLES_CODEX_SANDBOX).toBe("workspace-write");
  });

  it("codex-sdk 以外には ambient SATELLES_CODEX_SANDBOX を渡さない", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "claude" },
      { SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
      "spawn-claude",
    );
    expect(environment).not.toHaveProperty("SATELLES_CODEX_SANDBOX");
  });

  it("codex (terminal) delegation: LICTOR_CODEX_SANDBOX=danger-full-access を渡す", () => {
    const environment = buildSessionSpawnEnvironment(
      { provider: "codex", origin: "self", env: { CONCORDIA_DELEGATION_RUN_ID: "run-9" } },
      { SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
      "run-9",
    );
    expect(environment[LICTOR_CODEX_SANDBOX_ENV]).toBe("danger-full-access");
    expect(environment).not.toHaveProperty("SATELLES_CODEX_SANDBOX");
  });

  it("codex (terminal) forum session: 内部フラグがあれば LICTOR_CODEX_SANDBOX を渡す", () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex", forumSessionHostAccess: true },
      { SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
      "spawn-forum-codex",
    );
    expect(environment[LICTOR_CODEX_SANDBOX_ENV]).toBe("danger-full-access");
  });

  it("codex (terminal): 信頼できない起動・operator 未設定では渡さず、request / ambient の値も消す", () => {
    const adHoc = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex", env: { LICTOR_CODEX_SANDBOX: "danger-full-access", CONCORDIA_DELEGATION_RUN_ID: "run-1" } },
      {
        SATELLES_CODEX_SANDBOX: "danger-full-access",
        lictor_codex_sandbox: "danger-full-access",
      } as unknown as NodeJS.ProcessEnv,
      "another-spawn",
    );
    expect(Object.keys(adHoc).filter((k) => k.toUpperCase() === LICTOR_CODEX_SANDBOX_ENV)).toEqual([]);

    const notConfigured = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex", env: { CONCORDIA_DELEGATION_RUN_ID: "run-2" } },
      { SATELLES_CODEX_SANDBOX: "workspace-write" } as unknown as NodeJS.ProcessEnv,
      "run-2",
    );
    expect(notConfigured).not.toHaveProperty(LICTOR_CODEX_SANDBOX_ENV);

    const otherProvider = buildSessionSpawnEnvironment(
      { origin: "self", provider: "claude", forumSessionHostAccess: true },
      { SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
      "spawn-claude-forum",
    );
    expect(otherProvider).not.toHaveProperty(LICTOR_CODEX_SANDBOX_ENV);
  });

  it("codex (terminal) on macOS: env delta も同じ判定で LICTOR_CODEX_SANDBOX を決める", () => {
    const trusted = buildSpawnEnvDelta(
      { provider: "codex", origin: "self", env: { CONCORDIA_DELEGATION_RUN_ID: "run-mac" } },
      "run-mac",
      { SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
    );
    expect(trusted[LICTOR_CODEX_SANDBOX_ENV]).toBe("danger-full-access");
    const forged = buildSpawnEnvDelta(
      { origin: "self", provider: "codex", env: { LICTOR_CODEX_SANDBOX: "danger-full-access" } },
      "spawn-mac",
      { SATELLES_CODEX_SANDBOX: "danger-full-access" } as unknown as NodeJS.ProcessEnv,
    );
    expect(forged).not.toHaveProperty(LICTOR_CODEX_SANDBOX_ENV);
  });

  it("codex-sdk + runtime=wsl: SATELLES_* 4変数を子envに注入する", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex-sdk" },
      {
        CONCORDIA_SATELLES_CODEX_RUNTIME: "wsl",
        CONCORDIA_SATELLES_WSL_DISTRO: "Debian",
        CONCORDIA_SATELLES_WSL_USER: "dev",
        CONCORDIA_SATELLES_WSL_CODEX_BINARY: "/usr/local/bin/codex",
      } as unknown as NodeJS.ProcessEnv,
      "spawn-wsl",
    );
    expect(environment).toEqual(expect.objectContaining({
      SATELLES_CODEX_RUNTIME: "wsl",
      SATELLES_WSL_DISTRO: "Debian",
      SATELLES_WSL_USER: "dev",
      SATELLES_WSL_CODEX_BINARY: "/usr/local/bin/codex",
    }));
  });

  it("codex-sdk + runtime=wsl: 大文字小文字の異なる継承値で明示設定を上書きさせない", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex-sdk" },
      {
        CONCORDIA_SATELLES_CODEX_RUNTIME: "wsl",
        CONCORDIA_SATELLES_WSL_USER: "configured-user",
        satelles_wsl_user: "inherited-user",
      } as unknown as NodeJS.ProcessEnv,
      "spawn-wsl-case-insensitive",
    );
    expect(environment.SATELLES_WSL_USER).toBe("configured-user");
    expect(environment).not.toHaveProperty("satelles_wsl_user");
  });

  it("codex-sdk + runtime=wsl + 既定値: distro/user/binary は既定にフォールバック", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "codex-sdk" },
      { CONCORDIA_SATELLES_CODEX_RUNTIME: "wsl" } as unknown as NodeJS.ProcessEnv,
      "spawn-wsl-defaults",
    );
    expect(environment).toEqual(expect.objectContaining({
      SATELLES_CODEX_RUNTIME: "wsl",
      SATELLES_WSL_DISTRO: "Ubuntu",
      SATELLES_WSL_USER: "ubuntu",
      SATELLES_WSL_CODEX_BINARY: "codex",
    }));
  });

  it("codex-sdk 以外の provider は runtime=wsl でも SATELLES_* を混入しない", async () => {
    const environment = buildSessionSpawnEnvironment(
      { origin: "self", provider: "claude" },
      { CONCORDIA_SATELLES_CODEX_RUNTIME: "wsl" } as unknown as NodeJS.ProcessEnv,
      "spawn-claude",
    );
    expect(environment).not.toHaveProperty("SATELLES_CODEX_RUNTIME");
    expect(environment).not.toHaveProperty("SATELLES_WSL_DISTRO");
    expect(environment).not.toHaveProperty("SATELLES_WSL_USER");
    expect(environment).not.toHaveProperty("SATELLES_WSL_CODEX_BINARY");
  });

  it("不正な CONCORDIA_SATELLES_CODEX_RUNTIME は spawn env 構築時に例外", async () => {
    expect(() =>
      buildSessionSpawnEnvironment(
        { origin: "self", provider: "codex-sdk" },
        { CONCORDIA_SATELLES_CODEX_RUNTIME: "linux" } as unknown as NodeJS.ProcessEnv,
        "spawn-bad-runtime",
      ),
    ).toThrow(/^invalid CONCORDIA_SATELLES_CODEX_RUNTIME \(expected "native" or "wsl"\)$/);
  });

  it("不正な distro/user/codex binary は spawn env 構築時に例外", async () => {
    expect(() =>
      buildSessionSpawnEnvironment(
        { origin: "self", provider: "codex-sdk" },
        {
          CONCORDIA_SATELLES_CODEX_RUNTIME: "wsl",
          CONCORDIA_SATELLES_WSL_DISTRO: "Ubuntu & calc.exe",
        } as unknown as NodeJS.ProcessEnv,
        "spawn-bad-distro",
      ),
    ).toThrow(/^unsafe character in CONCORDIA_SATELLES_WSL_DISTRO$/);
  });
});

describe("buildSpawnIdentityEnv", () => {
  it("marks an intentional cwd as provided", async () => {
    expect(buildSpawnIdentityEnv({ cwd: "E:/Document/Ars/Lictor" }, "spawn-1")).toEqual({
      [CONCORDIA_SPAWN_ID_ENV]: "spawn-1",
      [CONCORDIA_SPAWN_CWD_MODE_ENV]: "provided",
    });
  });

  it("keeps default launcher cwd distinct from a caller-provided cwd", async () => {
    expect(
      buildSpawnIdentityEnv(
        { cwd: "E:/Document/Ars/Castra", cwdProvided: false },
        "spawn-2",
      ),
    ).toEqual({
      [CONCORDIA_SPAWN_ID_ENV]: "spawn-2",
      [CONCORDIA_SPAWN_CWD_MODE_ENV]: "omitted",
    });
  });
});

describe("codex-sdk (Satelles headless) spawn plumbing", () => {
  it("buildSatellesArgs: 委託 env があれば run、無ければ serve", async () => {
    expect(
      buildSatellesArgs(
        {
          origin: "self",
          provider: "codex-sdk",
          args: ["--model", "gpt-5.6-sol", "--effort", "xhigh"],
          env: { CONCORDIA_DELEGATION_PROMPT_FILE: "E:/tmp/prompt.md" },
        },
        ["satelles"],
      ),
    ).toEqual(["satelles", "run", "--model", "gpt-5.6-sol", "--effort", "xhigh"]);
    expect(
      buildSatellesArgs({ origin: "self", provider: "codex-sdk", args: ["--model", "gpt-5.6"] }, ["satelles"]),
    ).toEqual(["satelles", "serve", "--model", "gpt-5.6"]);
  });

  it("currentSatellesLauncher: 既定は PATH の satelles、env でトークン列を差し替え", async () => {
    expect(currentSatellesLauncher({} as NodeJS.ProcessEnv)).toEqual(["satelles"]);
    expect(
      currentSatellesLauncher({
        CONCORDIA_SATELLES_LAUNCHER: "node;E:/Document/Ars/Satelles/bin/satelles.mjs",
      } as NodeJS.ProcessEnv),
    ).toEqual(["node", "E:/Document/Ars/Satelles/bin/satelles.mjs"]);
    expect(
      currentSatellesLauncher({ CONCORDIA_SATELLES_LAUNCHER: " ; ; " } as NodeJS.ProcessEnv),
    ).toEqual(["satelles"]);
  });

  it("currentSatellesCodexRuntime: 既定 native、明示 wsl を受理、不正値は例外", async () => {
    expect(currentSatellesCodexRuntime({} as NodeJS.ProcessEnv)).toBe("native");
    expect(
      currentSatellesCodexRuntime({ CONCORDIA_SATELLES_CODEX_RUNTIME: "wsl" } as NodeJS.ProcessEnv),
    ).toBe("wsl");
    expect(() =>
      currentSatellesCodexRuntime({ CONCORDIA_SATELLES_CODEX_RUNTIME: "docker" } as NodeJS.ProcessEnv),
    ).toThrow(/^invalid CONCORDIA_SATELLES_CODEX_RUNTIME \(expected "native" or "wsl"\)$/);
  });

  it("currentSatellesWslDistro/User/CodexBinary: 既定値と危険文字の拒否", async () => {
    expect(currentSatellesWslDistro({} as NodeJS.ProcessEnv)).toBe("Ubuntu");
    expect(currentSatellesWslUser({} as NodeJS.ProcessEnv)).toBe("ubuntu");
    expect(currentSatellesWslCodexBinary({} as NodeJS.ProcessEnv)).toBe("codex");
    expect(
      currentSatellesWslDistro({ CONCORDIA_SATELLES_WSL_DISTRO: "Debian" } as NodeJS.ProcessEnv),
    ).toBe("Debian");
    expect(() =>
      currentSatellesWslUser({ CONCORDIA_SATELLES_WSL_USER: "user & whoami" } as NodeJS.ProcessEnv),
    ).toThrow(/^unsafe character in CONCORDIA_SATELLES_WSL_USER$/);
    expect(() =>
      currentSatellesWslCodexBinary(
        { CONCORDIA_SATELLES_WSL_CODEX_BINARY: "codex\ninject" } as NodeJS.ProcessEnv,
      ),
    ).toThrow(/^unsafe character in CONCORDIA_SATELLES_WSL_CODEX_BINARY$/);
  });

  it("buildHeadlessCmdArgs: wt.exe 経路と同じ escapeCmdArg で cmd.exe へ渡す", async () => {
    const tokens = ["C:/Program Files/Satelles/satelles.cmd", "run", "--model", "gpt-5.6"];
    const args = buildHeadlessCmdArgs(tokens);
    expect(args.slice(0, 3)).toEqual(["/d", "/s", "/c"]);
    expect(args[3]).toBe(tokens.map(escapeCmdArg).join(" "));
    // 先頭が引用符でない = cmd.exe の `/s` (先頭と末尾の引用符を剥がす) に触れないので、
    // 空白入り launcher パスでも起動コマンドが壊れない。
    expect(args[3]?.startsWith('"')).toBe(false);
  });

  it("HEADLESS_SPAWN_PROVIDERS: codex-sdk のみ headless", async () => {
    expect(HEADLESS_SPAWN_PROVIDERS.has("codex-sdk")).toBe(true);
    expect(HEADLESS_SPAWN_PROVIDERS.has("codex")).toBe(false);
    expect(SPAWN_PROVIDERS).toContain("codex-sdk");
  });
});

describe("macOS direct spawn plumbing", () => {
  it("marks Windows and macOS as supported interactive spawn platforms", async () => {
    expect(isInteractiveSpawnPlatformSupported("win32")).toBe(true);
    expect(isInteractiveSpawnPlatformSupported("darwin")).toBe(true);
    expect(isInteractiveSpawnPlatformSupported("linux")).toBe(false);
  });

  it("keeps launcher, provider, and user args as separate argv tokens", async () => {
    expect(
      buildDirectSpawnCommand(
        { origin: "self", provider: "codex", args: ["--model", "gpt-5.6-sol", "a & b"] },
        ["/usr/local/bin/node", "/workspace/Lictor/bin/lictor.mjs"],
      ),
    ).toEqual([
      "/usr/local/bin/node",
      "/workspace/Lictor/bin/lictor.mjs",
      "codex",
      "--model",
      "gpt-5.6-sol",
      "a & b",
    ]);
  });
});

describe("spawnSession の個人契約の判定 (spec/feature/personal-contract-auto-stop.md)", () => {
  it("self 以外の起点は、cwd の検証やプロセス起動より前に断る", async () => {
    for (const origin of ["self-automation", "other"] as const) {
      const result = await spawnSession({ provider: "claude", origin, cwd: "Z:/does-not-exist" });
      expect(result.ok).toBe(false);
      expect(result.ok ? "" : result.error).toContain(`personal_contract_unattended_launch_refused: origin=${origin}`);
    }
  });

  it("持ち主の起動 (origin=self) は判定を素通りし、以降の検証に進む", async () => {
    const result = await spawnSession({ origin: "self", provider: "claude", cwd: "Z:/does-not-exist" });
    expect(result.ok ? "" : result.error).not.toContain("personal_contract_unattended_launch_refused");
  });

  it("起点の無い要求 (型をすり抜けた呼び出し) は other として断る (fail-closed)", async () => {
    const result = await spawnSession({ provider: "claude", cwd: "Z:/does-not-exist" } as unknown as SpawnRequest);
    expect(result.ok ? "" : result.error).toContain("personal_contract_unattended_launch_refused: origin=other");
  });
});
