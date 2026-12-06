/**
 * 別アカウント (組織名義の API キー) でワンショット CLI を起動する (adapter)。
 *
 * 共有ライブラリ @ludiars/one-shot の起動 (spawnOneShot / execFileOneShot) は「個人契約で動かす」前提で、
 * 子の env から `ANTHROPIC_API_KEY` / `CODEX_API_KEY` を必ず外す (subscriptionEnvironment)。 ここでは
 * 実行ファイルの解決・モデル指定の解決は同じ prepareOneShot に任せ、 env だけを組み立て済みのもの
 * (separate-account-auth.ts) に差し替えて起動する。 キーは起動ごとの子の env にだけ入る。
 *
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT)
 */
import { spawn, execFile, type ChildProcessWithoutNullStreams, type ChildProcess, type ExecFileOptions } from "node:child_process";
import { prepareOneShot } from "@ludiars/one-shot";

/**
 * 起動時の env をそのまま子に渡す。 共有ライブラリが外す認証の env を、 組み立て済みの env から戻す。
 * それ以外 (Windows の git-bash の場所など共有ライブラリが足す値) は共有ライブラリの結果を使う。
 */
function launchEnv(prepared: NodeJS.ProcessEnv | undefined, built: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const env: NodeJS.ProcessEnv = { ...(prepared ?? {}) };
  for (const key of ["ANTHROPIC_API_KEY", "CLAUDE_CONFIG_DIR", "CLAUDE_CODE_SUBPROCESS_ENV_SCRUB", "CODEX_API_KEY", "CODEX_HOME"]) {
    if (built[key] !== undefined) env[key] = built[key];
  }
  return env;
}

/** 組み立て済みの env か (provider ごとに、 キーとログイン場所の分離が揃っていること)。 */
function requireBuiltEnv(provider: "claude" | "codex", env: NodeJS.ProcessEnv): void {
  const ready = provider === "claude"
    ? Boolean(env["ANTHROPIC_API_KEY"] && env["CLAUDE_CONFIG_DIR"])
    : Boolean(env["CODEX_API_KEY"] && env["CODEX_HOME"]);
  if (!ready) throw new Error(`separate account launch requires a built ${provider} environment`);
}

/** `claude -p` を別アカウントで起動する。 env は separateAccountClaudeLaunch の結果を渡す。 */
export function spawnSeparateAccountOneShot(
  file: string,
  args: readonly string[],
  options: { cwd?: string; env: NodeJS.ProcessEnv; detached?: boolean },
): ChildProcessWithoutNullStreams {
  requireBuiltEnv("claude", options.env);
  const launch = prepareOneShot(file, args, { cwd: options.cwd, env: options.env, detached: options.detached });
  const child = spawn(launch.file, launch.args, {
    ...launch.options,
    env: launchEnv(launch.options.env, options.env),
    stdio: ["pipe", "pipe", "pipe"],
  }) as ChildProcessWithoutNullStreams;
  // 認証や起動に失敗した CLI がプロンプトを読む前に終わると EPIPE になる。 結果は close で受ける。
  child.stdin.on("error", () => {});
  return child;
}

/** `codex exec` を別アカウントで起動する。 env は separateAccountCodexEnv の結果を渡す。 */
export function execFileSeparateAccountOneShot(
  file: string,
  args: readonly string[],
  options: ExecFileOptions & { env: NodeJS.ProcessEnv; encoding: "utf8" },
  callback: (error: Error | null, stdout: string, stderr: string) => void,
): ChildProcess {
  requireBuiltEnv("codex", options.env);
  const launch = prepareOneShot(file, args, options);
  return execFile(launch.file, launch.args, {
    ...(launch.options as ExecFileOptions),
    encoding: "utf8",
    env: launchEnv(launch.options.env, options.env),
  }, (error, stdout, stderr) => callback(error, String(stdout), String(stderr)));
}
