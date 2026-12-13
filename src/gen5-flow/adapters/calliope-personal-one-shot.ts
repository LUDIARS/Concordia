/**
 * Calliope のスキルを個人契約 (この PC の CLI ログイン) の `claude -p` で 1 回だけ走らせる
 * (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-04、 T9a の個人プロダクト `gen5-calliope`)。
 *
 * - 呼べるのは T9a が `personal` を返したときだけ (application/calliope-runner.ts が判定する)。
 * - ツール・MCP・スラッシュコマンドは使わせない (文章を返すだけ)。
 * - 作業ディレクトリはワークスペースの外の専用フォルダ (CLAUDE.md や project 設定を読ませない)。
 * - 別アカウントのキーは使わない。 親の `ANTHROPIC_API_KEY` は渡さず、 CLI のログインで動かす。
 * - プロンプトは stdin で渡す (長いプロンプトの Windows ENAMETOOLONG を避ける)。
 */
import { spawn as nodeSpawn } from "node:child_process";
import { mkdir } from "node:fs/promises";
import { homedir, tmpdir } from "node:os";
import { join } from "node:path";

const TIMEOUT_MS = 180_000;
const OUTPUT_LIMIT = 256_000;
const ERROR_MAX = 300;

/** ツール無しの会話だけにする引数 (runClaude の conversationOnly と同じ組)。 */
export const GEN5_CALLIOPE_PERSONAL_ARGS: readonly string[] = [
  "-p", "--tools=", "--strict-mcp-config", "--disable-slash-commands", "--safe-mode",
];

/** 子に渡さない env (Cc のフック・API キー。 キーがあると CLI のログインではなく API で動いてしまう)。 */
const DROPPED_ENV = ["CONCORDIA_HOOK", "ANTHROPIC_API_KEY", "ANTHROPIC_AUTH_TOKEN"] as const;

export function gen5CalliopePersonalEnv(parent: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const env: NodeJS.ProcessEnv = { ...parent };
  for (const key of DROPPED_ENV) delete env[key];
  return env;
}

/** ワークスペースの外の作業フォルダ (Windows は %LOCALAPPDATA%、 それ以外は ~/.cache)。 */
export function gen5CalliopeHome(env: NodeJS.ProcessEnv = process.env): string {
  const base = env.LOCALAPPDATA ?? (homedir() ? join(homedir(), ".cache") : tmpdir());
  return join(base, "Concordia", "gen5-calliope-home");
}

type SpawnLike = (file: string, args: readonly string[], options: { env: NodeJS.ProcessEnv; cwd: string })
  => import("node:child_process").ChildProcessWithoutNullStreams;

export interface Gen5CalliopePersonalDeps {
  spawn?: SpawnLike;
  /** claude CLI の起動先 (本番は rules/claude-runner.ts の claudeLaunch。 組み立て側が渡す)。 */
  launch: () => Promise<{ file: string; prefixArgs: readonly string[] }>;
  home?: string;
  timeoutMs?: number;
}

export function gen5PersonalOneShotWriter(deps: Gen5CalliopePersonalDeps) {
  const spawn = deps.spawn ?? ((file, args, options) => nodeSpawn(file, [...args], options));
  const launch = deps.launch;
  const timeoutMs = deps.timeoutMs ?? TIMEOUT_MS;
  return async (prompt: string): Promise<{ ok: true; text: string } | { ok: false; error: string }> => {
    const cwd = deps.home ?? gen5CalliopeHome();
    try {
      await mkdir(cwd, { recursive: true });
    } catch (e) {
      return { ok: false, error: `calliope_home_unavailable: ${(e as Error).message}`.slice(0, ERROR_MAX) };
    }
    const { file, prefixArgs } = await launch();
    return new Promise((resolve) => {
      let out = "";
      let err = "";
      let done = false;
      const finish = (result: { ok: true; text: string } | { ok: false; error: string }) => {
        if (done) return;
        done = true;
        clearTimeout(timer);
        resolve(result);
      };
      let child: ReturnType<SpawnLike>;
      try {
        child = spawn(file, [...prefixArgs, ...GEN5_CALLIOPE_PERSONAL_ARGS], { env: gen5CalliopePersonalEnv(process.env), cwd });
      } catch (e) {
        resolve({ ok: false, error: `spawn_failed: ${(e as Error).message}`.slice(0, ERROR_MAX) });
        return;
      }
      const timer = setTimeout(() => {
        // 先に結果を決める (kill が同期で close を起こしても時間切れとして返す)。
        finish({ ok: false, error: "personal_one_shot_timeout" });
        try { child.kill("SIGKILL"); } catch { /* already stopped */ }
      }, timeoutMs);
      child.stdout.setEncoding("utf8").on("data", (chunk: string) => { out = (out + chunk).slice(0, OUTPUT_LIMIT); });
      child.stderr.setEncoding("utf8").on("data", (chunk: string) => { err = (err + chunk).slice(0, 4_000); });
      child.stdin.on("error", () => { /* close が結果を決める */ });
      child.on("error", (e) => finish({ ok: false, error: `claude_cli_error: ${e.message}`.slice(0, ERROR_MAX) }));
      child.on("close", (code) => {
        if (code === 0 && out.trim() !== "") finish({ ok: true, text: out });
        else finish({ ok: false, error: (err.trim() || `claude_exit_${code ?? "null"}`).slice(0, ERROR_MAX) });
      });
      child.stdin.end(prompt);
    });
  };
}
