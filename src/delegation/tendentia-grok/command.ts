/**
 * 公式の Grok CLI を、画面を開かずに 1 回だけ動かすときの引数・環境・実行ファイル。
 *
 * - `-p` と `--output-format json` は公式が自動化用に案内している形。改造した CLI や対話の画面は使わない。
 * - 外のページと投稿を読ませるので、端末・ファイル・子エージェント・MCP の道具は渡さない。
 *   許可の一覧 (`--tools`) は X の検索と一緒に指定すると効かないという報告があるため、禁止の一覧と
 *   「許可した道具以外は動かさない」(`dontAsk`) を重ねる。
 * - `XAI_API_KEY` があると、本人のログインではなく API の鍵で動くので渡さない。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

import { existsSync } from "node:fs";
import { homedir } from "node:os";
import { delimiter, join } from "node:path";

export const GROK_MAX_TURNS = 60;

/** 使わせない組み込みの道具 (版によって名前が違うものは両方書く)。 */
export const GROK_DISALLOWED_TOOLS = [
  "run_terminal_cmd", "run_terminal_command", "read_file", "list_dir", "grep", "search_replace", "write",
  "memory_search", "spawn_subagent", "Agent",
] as const;

const ALLOWED_RULES = ["WebSearch", "WebFetch"] as const;
const DENIED_RULES = ["Bash", "Read", "Edit", "Write", "Grep", "MCPTool"] as const;

export function grokHeadlessArgs(input: { prompt: string; model: string; home: string }): string[] {
  return [
    "-p", input.prompt, "--verbatim",
    "--output-format", "json",
    "--model", input.model,
    "--cwd", input.home,
    "--no-auto-update", "--no-subagents",
    "--max-turns", String(GROK_MAX_TURNS),
    "--permission-mode", "dontAsk",
    "--disallowed-tools", GROK_DISALLOWED_TOOLS.join(","),
    ...ALLOWED_RULES.flatMap((rule) => ["--allow", rule]),
    ...DENIED_RULES.flatMap((rule) => ["--deny", rule]),
  ];
}

/** 子に渡す env の名前。これ以外 (Concordia の合言葉・フックの印・API の鍵) は渡さない。 */
const ENV_ALLOWED = new Set([
  "PATH", "PATHEXT", "SYSTEMROOT", "SYSTEMDRIVE", "WINDIR", "COMSPEC", "TEMP", "TMP", "TMPDIR",
  "USERPROFILE", "HOMEDRIVE", "HOMEPATH", "HOME", "USERNAME", "USER", "APPDATA", "LOCALAPPDATA", "PROGRAMDATA",
  "PROGRAMFILES", "PROGRAMFILES(X86)", "LANG", "LC_ALL", "LC_CTYPE", "TZ",
  "HTTP_PROXY", "HTTPS_PROXY", "NO_PROXY", "SSL_CERT_FILE", "SSL_CERT_DIR", "GROK_HOME",
]);

export function grokHeadlessEnv(parent: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const env: NodeJS.ProcessEnv = {};
  for (const [key, value] of Object.entries(parent)) if (ENV_ALLOWED.has(key.toUpperCase())) env[key] = value;
  return env;
}

/** ワークスペースの外の、空の作業フォルダ (プロジェクトの設定や AGENTS.md を読ませない)。 */
export function grokHeadlessHome(env: NodeJS.ProcessEnv = process.env): string {
  return join(env.LOCALAPPDATA ?? join(homedir(), ".cache"), "Concordia", "tendentia-grok-home");
}

/**
 * Grok CLI の場所。インストーラの既定 (`~/.grok/bin`) を先に見て、無ければ PATH。
 * Windows では cmd.exe を挟まず `.exe` だけを起こす (見つからなければ null)。
 */
export function resolveGrokBinary(
  env: NodeJS.ProcessEnv = process.env,
  exists: (path: string) => boolean = existsSync,
  platform: NodeJS.Platform = process.platform,
): string | null {
  const name = platform === "win32" ? "grok.exe" : "grok";
  const home = env.GROK_HOME?.trim() || join(env.USERPROFILE?.trim() || env.HOME?.trim() || homedir(), ".grok");
  const path = Object.entries(env).find(([key]) => key.toUpperCase() === "PATH")?.[1] ?? "";
  for (const dir of [join(home, "bin"), ...path.split(delimiter).filter(Boolean)]) {
    const candidate = join(dir, name);
    if (exists(candidate)) return candidate;
  }
  return null;
}
