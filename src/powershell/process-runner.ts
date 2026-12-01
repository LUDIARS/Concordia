/**
 * Windows PowerShell 5.1 を 1 回起動する adapter。
 *
 * shell は挟まず、本文は Base64 にして `-Command` の固定の前置きから読み込む (引数の引用を崩さず、
 * 一時ファイルを作らない)。 `-EncodedCommand` は標準エラーが CLIXML になるので使わない。
 * 子へ渡す環境変数は Windows の基本の許可一覧だけで、Cc が持つトークンは渡さない。
 *
 * @implements CC-PSRUN-03
 */

import { execFile, spawn, type ChildProcess } from "node:child_process";
import { join } from "node:path";
import { windowsTreeKillArgs } from "../processes/runner.js";
import type { PowerShellExecution } from "./types.js";

export interface PowerShellProcessInput {
  command: string;
  cwd: string;
  timeoutMs: number;
  /** 1 ストリームあたりの保持上限 (byte)。 */
  maxOutputBytes: number;
  env: NodeJS.ProcessEnv;
}

const PASSTHROUGH_ENV = [
  "SystemRoot", "windir", "SystemDrive", "Path", "PATHEXT", "ComSpec", "TEMP", "TMP",
  "USERPROFILE", "HOMEDRIVE", "HOMEPATH", "APPDATA", "LOCALAPPDATA", "ProgramData",
  "ProgramFiles", "ProgramFiles(x86)", "ProgramW6432", "CommonProgramFiles",
  "CommonProgramFiles(x86)", "CommonProgramW6432", "ALLUSERSPROFILE", "PUBLIC",
  "COMPUTERNAME", "USERNAME", "USERDOMAIN", "LOGONSERVER", "OS", "DriverData",
  "PROCESSOR_ARCHITECTURE", "NUMBER_OF_PROCESSORS",
] as const;

/** 親の PSModulePath は渡さない (PowerShell 7 由来の値だと 5.1 のモジュール読み込みが壊れる)。 */
export function powerShellEnvironment(source: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const allowed = new Set(PASSTHROUGH_ENV.map((name) => name.toLowerCase()));
  return Object.fromEntries(Object.entries(source).filter(([name]) => allowed.has(name.toLowerCase())));
}

/** 本文より先に UTF-8 を設定する (本文の構文エラーも UTF-8 で返る)。 二重引用符は使わない。 */
const PRELUDE = [
  "$ProgressPreference = 'SilentlyContinue'",
  "[Console]::OutputEncoding = New-Object System.Text.UTF8Encoding $false",
  "$OutputEncoding = [Console]::OutputEncoding",
].join("; ");
/** 最後の文の成否を終了コードにする。 外部コマンドの終了コードは保つ。 */
const EPILOGUE = "if (-not $?) { if ($LASTEXITCODE) { exit $LASTEXITCODE }; exit 1 }\nexit 0";
/** 停止後や終了後に、子孫がパイプを握り続ける場合の打ち切り。 */
const PIPE_GRACE_MS = 3_000;

export function powerShellArguments(command: string): string[] {
  const encoded = Buffer.from(`${command}\n${EPILOGUE}\n`, "utf16le").toString("base64");
  const load = `[Text.Encoding]::Unicode.GetString([Convert]::FromBase64String('${encoded}'))`;
  return [
    "-NoLogo", "-NoProfile", "-NonInteractive", "-OutputFormat", "Text",
    "-Command", `${PRELUDE}; & ([ScriptBlock]::Create(${load}))`,
  ];
}

function capture(limit: number) {
  const chunks: Buffer[] = [];
  let size = 0;
  let truncated = false;
  return {
    push(chunk: Buffer): void {
      const room = limit - size;
      if (chunk.length > room) truncated = true;
      if (room <= 0) return;
      const kept = chunk.length > room ? chunk.subarray(0, room) : chunk;
      chunks.push(kept);
      size += kept.length;
    },
    result(): { text: string; truncated: boolean } {
      let text = Buffer.concat(chunks).toString("utf8").replace(/^﻿/, "");
      // 切れ目の行は伏せ字の形が崩れうるので捨てる。
      if (truncated) text = text.slice(0, Math.max(0, text.lastIndexOf("\n") + 1));
      return { text, truncated };
    },
  };
}

function killTree(child: ChildProcess): void {
  if (!child.pid || child.exitCode !== null) return;
  execFile("taskkill.exe", windowsTreeKillArgs(child.pid), { windowsHide: true }, (error) => {
    // taskkill が失敗しても親だけは確実に止める。
    if (error) child.kill();
  });
}

export function runPowerShellProcess(input: PowerShellProcessInput): Promise<PowerShellExecution> {
  if (process.platform !== "win32") return Promise.reject(new Error("PowerShell の実行は Windows でだけ使えます"));
  // 環境変数名の大文字小文字は起動元で変わる (SystemRoot / SYSTEMROOT)。
  const systemRoot = Object.entries(input.env).find(([name]) => name.toLowerCase() === "systemroot")?.[1];
  if (!systemRoot) return Promise.reject(new Error("SystemRoot が無いため powershell.exe を特定できません"));
  const executable = join(systemRoot, "System32", "WindowsPowerShell", "v1.0", "powershell.exe");

  return new Promise((resolve, reject) => {
    const started = Date.now();
    const stdout = capture(input.maxOutputBytes);
    const stderr = capture(input.maxOutputBytes);
    const child = spawn(executable, powerShellArguments(input.command), {
      cwd: input.cwd,
      env: powerShellEnvironment(input.env),
      windowsHide: true,
      shell: false,
      stdio: ["ignore", "pipe", "pipe"],
    });
    let timedOut = false;
    let settled = false;
    let grace: NodeJS.Timeout | null = null;
    const finish = (exitCode: number | null): void => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      if (grace) clearTimeout(grace);
      child.stdout?.destroy();
      child.stderr?.destroy();
      const out = stdout.result();
      const err = stderr.result();
      resolve({
        exitCode: timedOut ? null : exitCode,
        timedOut,
        stdout: out.text,
        stderr: err.text,
        stdoutTruncated: out.truncated,
        stderrTruncated: err.truncated,
        durationMs: Date.now() - started,
      });
    };
    const timer = setTimeout(() => {
      timedOut = true;
      killTree(child);
      grace ??= setTimeout(() => finish(null), PIPE_GRACE_MS);
    }, input.timeoutMs);
    child.stdout?.on("data", (chunk: Buffer) => stdout.push(chunk));
    child.stderr?.on("data", (chunk: Buffer) => stderr.push(chunk));
    child.on("error", (error) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      if (grace) clearTimeout(grace);
      reject(error);
    });
    child.on("exit", (code) => {
      if (grace) clearTimeout(grace);
      grace = setTimeout(() => finish(code), PIPE_GRACE_MS);
    });
    child.on("close", (code) => finish(code));
  });
}
