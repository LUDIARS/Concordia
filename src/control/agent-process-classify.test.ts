import { describe, expect, it } from "vitest";
import {
  classifyKind,
  commandExecutable,
  extractSessionId,
  isShellWrapperCommand,
} from "./agent-process-classify.js";
import { parsePosixProcLine, parseWindowsProcLine } from "./reaper.js";

// 2026-08-08 に実測した実コマンドライン。spawn は cmd /d /s /c 経由で Lictor を起動するため、
// ラッパと本体の両方に lictor.mjs が現れる。
const SHELL_WRAPPER =
  'cmd.exe /d /s /c "^"node^" ^"C:\\workspace\\Lictor\\bin\\lictor.mjs^" ^"claude^" ^"--model^" ^"claude-opus-5^" & exit 0"';
const LICTOR_BODY = '"node"  "C:\\workspace\\Lictor\\bin\\lictor.mjs" "claude" "--model" "claude-opus-5"';
const AGENT_CLIENT =
  '"C:\\Program Files\\nodejs\\node.exe" C:/workspace/Concordia/tools/concordia-agent-client.mjs --session abc-123 --url ws://127.0.0.1:11111/ws';
const WT_LAUNCHER =
  '"C:\\Program Files\\WindowsApps\\Microsoft.WindowsTerminal_1.21.10351.0_x64__8wekyb3d8bbwe\\WindowsTerminal.exe" --window 0 new-tab --title x cmd /d /s /c "node C:\\workspace\\Lictor\\bin\\lictor.mjs claude"';

describe("isShellWrapperCommand", () => {
  it("detects the cmd /d /s /c wrapper used by spawn", () => {
    expect(isShellWrapperCommand(SHELL_WRAPPER)).toBe(true);
  });

  it("detects POSIX sh -c delegation", () => {
    expect(isShellWrapperCommand("/bin/sh -c 'node bin/lictor.mjs claude'")).toBe(true);
    expect(isShellWrapperCommand("bash -lc 'node bin/lictor.mjs claude'")).toBe(true);
    expect(isShellWrapperCommand("bash -x -c 'node bin/lictor.mjs claude'")).toBe(true);
  });

  it("does not treat the agent process itself as a wrapper", () => {
    expect(isShellWrapperCommand(LICTOR_BODY)).toBe(false);
    expect(isShellWrapperCommand(AGENT_CLIENT)).toBe(false);
  });
});

describe("classifyKind", () => {
  it("classifies the Lictor body but not its shell wrapper", () => {
    expect(classifyKind(LICTOR_BODY)).toBe("lictor");
    expect(classifyKind(SHELL_WRAPPER)).toBe(null);
  });

  it("classifies agent-client", () => {
    expect(classifyKind(AGENT_CLIENT)).toBe("agent-client");
  });

  it("rejects a shell image even when the command line looks bare", () => {
    // conhost/cmd が引数だけ引き継いだような形でも image 名で弾く。
    expect(classifyKind('"node" "bin/lictor.mjs"', "cmd.exe")).toBe(null);
    expect(classifyKind('"node" "bin/lictor.mjs"', "node.exe")).toBe("lictor");
  });

  it("ignores unrelated processes", () => {
    expect(classifyKind('"node" "dist/server.js"')).toBe(null);
  });

  // 2026-10-12: WT が無い状態で Cc が `wt new-tab` すると WindowsTerminal.exe 自体が
  // 起動命令をコマンドラインに持ち、孤児 Lictor と誤判定されて窓ごと tree-kill された。
  it("does not classify Windows Terminal launching a Lictor tab", () => {
    expect(classifyKind(WT_LAUNCHER)).toBe(null);
    expect(classifyKind(WT_LAUNCHER, "WindowsTerminal.exe")).toBe(null);
    expect(classifyKind(WT_LAUNCHER, "wt.exe")).toBe(null);
    expect(classifyKind(WT_LAUNCHER, "OpenConsole.exe")).toBe(null);
  });

  it("keeps classifying node-launched agent processes", () => {
    expect(classifyKind(LICTOR_BODY)).toBe("lictor");
    expect(classifyKind(AGENT_CLIENT)).toBe("agent-client");
    expect(classifyKind('"C:\\Program Files\\nodejs\\node.exe" "C:\\workspace\\Lictor\\bin\\lictor.mjs" claude')).toBe(
      "lictor",
    );
    expect(classifyKind("/usr/bin/node bin/lictor.mjs claude")).toBe("lictor");
    expect(classifyKind(LICTOR_BODY, "node.exe")).toBe("lictor");
  });

  it("rejects a node command line when the image is not node", () => {
    expect(classifyKind(LICTOR_BODY, "WindowsTerminal.exe")).toBe(null);
  });

  // 2026-12-30: C++ 版 Lictor は実行ファイル自身が本体 (node を介さない)。
  describe("native (C++) Lictor", () => {
    const NATIVE_BODY = '"C:\\Users\\u\\AppData\\Local\\Programs\\Lictor\\lictor.exe" claude --model claude-opus-5';
    const NATIVE_WRAPPER = 'cmd.exe /d /s /c "^"C:\\Users\\u\\AppData\\Local\\Programs\\Lictor\\lictor.exe^" ^"claude^" & exit 0"';
    const NATIVE_WT =
      '"C:\\Program Files\\WindowsApps\\Microsoft.WindowsTerminal_1.21.10351.0_x64__8wekyb3d8bbwe\\WindowsTerminal.exe" --window 0 new-tab cmd /d /s /c "C:\\Lictor\\lictor.exe claude"';

    it("classifies the exe itself as lictor", () => {
      expect(classifyKind(NATIVE_BODY)).toBe("lictor");
      expect(classifyKind(NATIVE_BODY, "lictor.exe")).toBe("lictor");
      expect(classifyKind("C:/build/lictor-cpp.exe claude", "lictor-cpp.exe")).toBe("lictor");
      expect(classifyKind("/usr/local/bin/lictor claude")).toBe("lictor");
      expect(classifyKind("./build/lictor-cpp codex")).toBe("lictor");
    });

    it("does not classify its shell wrapper or Windows Terminal launcher", () => {
      expect(classifyKind(NATIVE_WRAPPER)).toBe(null);
      expect(classifyKind(NATIVE_WRAPPER, "cmd.exe")).toBe(null);
      expect(classifyKind(NATIVE_WT)).toBe(null);
      expect(classifyKind(NATIVE_WT, "WindowsTerminal.exe")).toBe(null);
    });

    it("rejects a native command line when the image is something else", () => {
      expect(classifyKind(NATIVE_BODY, "cmd.exe")).toBe(null);
      expect(classifyKind(NATIVE_BODY, "node.exe")).toBe(null);
    });

    it("does not match other executables whose name only contains lictor", () => {
      expect(classifyKind('"C:\\tools\\lictor-link.exe" serve')).toBe(null);
      expect(classifyKind('"C:\\tools\\mylictor.exe" claude')).toBe(null);
    });
  });
});

describe("commandExecutable", () => {
  it("reads the quoted or bare first token", () => {
    expect(commandExecutable(WT_LAUNCHER)).toBe(
      "C:\\Program Files\\WindowsApps\\Microsoft.WindowsTerminal_1.21.10351.0_x64__8wekyb3d8bbwe\\WindowsTerminal.exe",
    );
    expect(commandExecutable("  /usr/bin/node bin/lictor.mjs")).toBe("/usr/bin/node");
  });
});

describe("reaper proc line parsers", () => {
  it("apply the same node-only classification", () => {
    expect(parseWindowsProcLine(`100\t600\t${WT_LAUNCHER}`)).toBe(null);
    expect(parseWindowsProcLine(`101\t600\t${LICTOR_BODY}`)?.kind).toBe("lictor");
    expect(parsePosixProcLine("102 600 /usr/bin/node bin/lictor.mjs claude")?.kind).toBe("lictor");
    expect(parsePosixProcLine("103 600 /bin/sh -c 'node bin/lictor.mjs claude'")).toBe(null);
  });
});

describe("extractSessionId", () => {
  it("reads --session", () => {
    expect(extractSessionId(AGENT_CLIENT)).toBe("abc-123");
  });

  it("returns null when absent", () => {
    expect(extractSessionId(LICTOR_BODY)).toBe(null);
  });
});
