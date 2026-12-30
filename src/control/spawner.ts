/**
 * Spawn a new lictor-wrapped agent session. Windows uses Windows Terminal;
 * macOS opens Terminal.app so the wrapped agent remains interactive and
 * observable. Other platforms return a structured error.
 */

import { spawn } from "node:child_process";
import { randomUUID } from "node:crypto";
import { stat } from "node:fs/promises";
import { pathExists } from "../shared/fs-async.js";
import { resolve as resolvePath } from "node:path";

import { readConfiguredWorkspaceRoots } from "../config/workspace-roots.js";
import { prepareSessionGitHooks, applySessionGitHooks } from "./session-git-hooks.js";
import { withInternalAgentSettings } from "./internal-agent-settings.js";
import { LICTOR_INITIAL_PROMPT_FILE_ENV } from "./launch-brief/launch-argument.js";
import { reportError } from "../errors.js";
import { createChildLogger } from "../shared/logger.js";
import {
  personalContractLaunchRefusal,
  type LaunchOrigin,
} from "../personal-contract/launch-origin.js";
import { SESSION_SECRET_ENV } from "../personal-contract/session-secret.js";
import { OWNER_STAMP_TOKEN_ENV } from "../shared/owner-stamp-token.js";
import { REMOTE_CALLER_TOKEN_ENV } from "../shared/remote-caller-token.js";
import { TENDENTIA_CALLER_TOKEN_ENV } from "../shared/tendentia-caller-token.js";
import { WIDGET_CALLER_TOKEN_ENV } from "../shared/widget-caller-token.js";

const log = createChildLogger("spawner");

export type SpawnMode = "tab" | "window";
/**
 * 起動可能な provider. Lictor の PROVIDERS に対応する名前と 1:1 で揃える.
 * 新 provider 追加時はここと Lictor の `src/provider.ts`、 API 側の validation
 * (このファイル中の SPAWN_PROVIDERS、 spawn / admin/spawn-session ハンドラ) を
 * 同時に更新する.
 */
export type SpawnProvider = "claude" | "codex" | "codex-sdk" | "gemini" | "agy" | "grok" | "gemma4-12";

/** Runtime 用 provider allow-list. API 側の validation で参照する. */
export const SPAWN_PROVIDERS: readonly SpawnProvider[] = ["claude", "codex", "codex-sdk", "gemini", "agy", "grok", "gemma4-12"];

/**
 * codex-sdk (Satelles) はウィンドウ / PTY / Lictor を使わないヘッドレス spawn。
 * wt.exe 経路とは別に、 satelles CLI を detached child として直接起動する。
 */
export const HEADLESS_SPAWN_PROVIDERS: ReadonlySet<SpawnProvider> = new Set(["codex-sdk"]);

export function isInteractiveSpawnPlatformSupported(
  platform: NodeJS.Platform = process.platform,
): boolean {
  return platform === "win32" || platform === "darwin";
}

export function isSpawnProvider(v: unknown): v is SpawnProvider {
  return typeof v === "string" && (SPAWN_PROVIDERS as readonly string[]).includes(v);
}

export interface SpawnRequest {
  /** Internal only: prepared by spawnSession, never taken from HTTP/env input. */
  gitHooksDirectory?: string;
  provider: SpawnProvider;
  /**
   * Internal only: 起点 (設計 v0.4 §6)。HTTP / env からは受け取らない。必須で、self 以外は個人契約
   * (この PC の CLI ログイン) では起動しない。呼び出し側は起点を必ず決めて渡す
   * (spec/feature/personal-contract-auto-stop.md)。
   */
  origin: LaunchOrigin;
  /**
   * Internal only: 個人プロダクトの名前 (launch-origin.ts の PERSONAL_PRODUCT_LAUNCHES)。一覧にある名前なら
   * `self-automation` でも個人契約で起動する。HTTP / env からは受け取らない。
   */
  personalProduct?: string | null;
  args?: string[];
  cwd?: string;
  /**
   * true when the caller intentionally selected a project cwd. false means
   * Concordia supplied only a launcher/default cwd and the project is still
   * unknown. When omitted, the presence of `cwd` is treated as intentional.
   */
  cwdProvided?: boolean;
  mode?: SpawnMode;
  title?: string;
  env?: Record<string, string>;
  /** pending spawn と SessionStart を cwd ではなく一意に結ぶ相関 ID。 */
  spawnId?: string;
  /**
   * Internal only: set by the forum template launch in /v1/admin/spawn-session,
   * never taken from HTTP/env input. Lets a Cc-managed forum Codex session
   * (terminal `codex` or Satelles) receive the operator's danger-full-access
   * sandbox like a delegation run.
   */
  forumSessionHostAccess?: boolean;
}

export interface SpawnResultOk {
  ok: true;
  command: string[];
  pid: number | null;
}

export interface SpawnResultErr {
  ok: false;
  error: string;
}

export type SpawnResult = SpawnResultOk | SpawnResultErr;

/** Lictor forwards these values into session registration metadata. */
export const CONCORDIA_SPAWN_ID_ENV = "CONCORDIA_SPAWN_ID";
export const CONCORDIA_SPAWN_CWD_MODE_ENV = "CONCORDIA_SPAWN_CWD_MODE";
export type SpawnCwdMode = "provided" | "omitted";

/**
 * Stamp every Cc-originated interactive spawn with an unforgeable correlation
 * id plus the caller's cwd intent. Values supplied through req.env are
 * overwritten by spawnSession, so external callers cannot impersonate a
 * different pending spawn.
 */
export function buildSpawnIdentityEnv(
  req: Pick<SpawnRequest, "cwd" | "cwdProvided">,
  spawnId: string = randomUUID(),
): Record<string, string> {
  const cwdProvided = req.cwdProvided ?? Boolean(req.cwd?.trim());
  return {
    [CONCORDIA_SPAWN_ID_ENV]: spawnId,
    [CONCORDIA_SPAWN_CWD_MODE_ENV]: cwdProvided ? "provided" : "omitted",
  };
}

/**
 * Lictor の起動コマンド (launcher) を解決する関数。 既定は PATH 上の `lictor`。
 * server 起動時に AdminState 由来の resolver を注入すると、 dev/prod モードや
 * 明示パスを spawn のたびに反映できる (setLictorLauncherResolver)。
 */
let lictorLauncherResolver: () => string[] | Promise<string[]> = () => ["lictor"];

/** Lictor launcher の解決関数を差し替える (server 起動時に AdminState を束ねて注入)。 */
export function setLictorLauncherResolver(fn: () => string[] | Promise<string[]>): void {
  lictorLauncherResolver = fn;
}

/** 現在の launcher トークン列 (空配列は無効とみなし bare `lictor` にフォールバック)。 */
async function currentLictorLauncher(): Promise<string[]> {
  try {
    const l = await lictorLauncherResolver();
    return Array.isArray(l) && l.length > 0 ? l : ["lictor"];
  } catch {
    return ["lictor"];
  }
}

/**
 * Satelles (codex-sdk headless runner) の起動コマンド resolver。 既定は PATH 上の
 * `satelles`。 `CONCORDIA_SATELLES_LAUNCHER` で明示パスに差し替え可能
 * (dev checkout の bin/satelles.mjs を node で指す等、 セミコロン区切りトークン)。
 */
export function currentSatellesLauncher(env: NodeJS.ProcessEnv = process.env): string[] {
  const raw = env.CONCORDIA_SATELLES_LAUNCHER?.trim();
  if (!raw) return ["satelles"];
  const tokens = raw.split(";").map((t) => t.trim()).filter(Boolean);
  return tokens.length > 0 ? tokens : ["satelles"];
}

/**
 * headless spawn の argv / env トークン検証 (Windows では cmd.exe 経由で走る)。 argv の
 * 実際の無害化は buildHeadlessCmdArgs の escapeCmdArg が行い、 これはその手前の
 * fail-fast な追加防御。 Satelles WSL runtime env (distro/user/codex binary) の
 * バリデーションにも同じ危険文字集合を使う (validateSatellesWslToken 参照)。
 * `%` を落とすのが要点: cmd.exe の `%VAR%` 展開は `^` エスケープより前段で走るため
 * escapeCmdArg でも塞ぎきれず、 通せば親プロセスの環境変数値 (認証情報を含み得る) が
 * 子のコマンドラインへ混入する。
 */
const HEADLESS_ARG_UNSAFE_RE = /[\0\r\n&|<>^"%]/u;

export type SatellesCodexRuntime = "native" | "wsl";

/**
 * codex-sdk (Satelles) が内部の codex をどこで動かすか。 既定 `native` は Windows 上で
 * 直接、 `wsl` は WSL 内の Linux codex を起動する (Windows 版 codex の
 * CreateProcessWithLogonW 経由 lsass ログオンセッションリーク — upstream #33356 /
 * #35940 — の回避策。 Satelles 側は PR#579 で実装済み)。
 *
 * `CONCORDIA_SATELLES_CODEX_RUNTIME` が `native`/`wsl` 以外なら fail-fast する
 * (§無言のフォールバック禁止: 誤字った値が黙って native 扱いになると、 リーク回避が
 * 効いていないまま気付かれない)。
 */
export function currentSatellesCodexRuntime(env: NodeJS.ProcessEnv = process.env): SatellesCodexRuntime {
  const raw = env.CONCORDIA_SATELLES_CODEX_RUNTIME?.trim();
  if (!raw) return "native";
  if (raw === "native" || raw === "wsl") return raw;
  throw new Error('invalid CONCORDIA_SATELLES_CODEX_RUNTIME (expected "native" or "wsl")');
}

/** runtime=wsl のときに codex を起動する WSL ディストリ名 (既定 Ubuntu)。 */
export function currentSatellesWslDistro(env: NodeJS.ProcessEnv = process.env): string {
  return validateSatellesWslToken("CONCORDIA_SATELLES_WSL_DISTRO", env.CONCORDIA_SATELLES_WSL_DISTRO, "Ubuntu");
}

/** runtime=wsl のときに codex を起動する WSL 内ユーザー名 (既定 ubuntu)。 */
export function currentSatellesWslUser(env: NodeJS.ProcessEnv = process.env): string {
  return validateSatellesWslToken("CONCORDIA_SATELLES_WSL_USER", env.CONCORDIA_SATELLES_WSL_USER, "ubuntu");
}

/** runtime=wsl のときに WSL 内で起動する codex 実行ファイル名 / パス (既定 codex)。 */
export function currentSatellesWslCodexBinary(env: NodeJS.ProcessEnv = process.env): string {
  return validateSatellesWslToken(
    "CONCORDIA_SATELLES_WSL_CODEX_BINARY",
    env.CONCORDIA_SATELLES_WSL_CODEX_BINARY,
    "codex",
  );
}

/**
 * WSL runtime env 値の共通バリデーション。 これらは buildSessionSpawnEnvironment を
 * 経由して子プロセスの env にそのまま入り、 headless spawn は cmd.exe 経由で
 * 起動する (HEADLESS_ARG_UNSAFE_RE と同じ危険文字集合を禁止して CWE-78 を防ぐ)。
 * 不正な値は fail-fast (無言で既定へ差し替えない)。
 */
function validateSatellesWslToken(envName: string, raw: string | undefined, fallback: string): string {
  const value = raw?.trim();
  if (!value) return fallback;
  if (HEADLESS_ARG_UNSAFE_RE.test(value)) {
    throw new Error(`unsafe character in ${envName}`);
  }
  return value;
}

/**
 * spawn する Lictor へ「接続先 Concordia の住所」を渡すための resolver。 server 起動時に
 * 自分の listen アドレス (cfg.host / cfg.port) を束ねて注入する (setConcordiaAddress)。
 * 未注入なら何も足さない (= Lictor 側の既定 / 既存 env にフォールバック)。
 */
let concordiaAddressResolver: (() => { host: string; port: number }) | null = null;
let workspaceRootsResolver: (() => string[]) | null = null;

/** spawn 子 (Lictor) へ注入する Concordia 住所の解決関数を差し替える (server 起動時)。 */
export function setConcordiaAddress(fn: () => { host: string; port: number }): void {
  concordiaAddressResolver = fn;
}

/**
 * workspace/Castra root 群を runtime 設定から解決する resolver を差し替える。
 *
 * 以前は「Session cwd として禁止するリスト」を組み立てるためだけに使っていたが、
 * cwd=workspace root 自体は禁止しない方針に変更した (validateProjectCwd 参照:
 * 本来のリスクは Castra 自体への破壊的 git 操作であって、 cwd の選択そのものではない)。
 * root 群の解決先は残しておき、 Castra 向けの操作ガードが将来 cwd 判定を必要とする
 * 場合に再利用できるようにする。
 */
export function setWorkspaceRootsResolver(fn: () => string[]): void {
  workspaceRootsResolver = fn;
}

/**
 * Concordia 自身の listen アドレスを spawn 子 (Lictor) 向けの env に変換する (pure)。
 *
 * Lictor は CONCORDIA_HOST / CONCORDIA_PORT で接続先を決めるが、 これを ambient env の
 * 継承に頼ると Concordia の実 listen port (config 既定 11111) と Lictor 既定 (17330) が
 * 食い違って疎通しない。 spawn する Concordia が自分の住所を明示注入することで、 起動された
 * Lictor は必ず spawning Concordia を指す。
 *
 * bind host が wildcard (0.0.0.0 / ::) のときは client から到達できないため loopback へ
 * 寄せる (Lictor は同一ホスト上の sidecar)。
 */
export function buildConcordiaAddressEnv(host: string, port: number): Record<string, string> {
  const out: Record<string, string> = {};
  const h = (host ?? "").trim();
  if (h) out.CONCORDIA_HOST = h === "0.0.0.0" || h === "::" ? "127.0.0.1" : h;
  if (Number.isFinite(port) && port > 0) out.CONCORDIA_PORT = String(port);
  return out;
}

/** resolver が注入済みなら Concordia 住所 env を返す。 未注入 / 失敗時は空 (素通し)。 */
function currentConcordiaAddressEnv(): Record<string, string> {
  if (!concordiaAddressResolver) return {};
  try {
    const { host, port } = concordiaAddressResolver();
    return buildConcordiaAddressEnv(host, port);
  } catch {
    return {};
  }
}

/**
 * cmd.exe へ 1 つのコマンドラインとして渡す文字列を組み立てる際に、 引数中の
 * シェルメタ文字 (`&` `|` `<` `>` `^` `%` `"` `!` 等) がコマンド区切り/
 * リダイレクト/変数展開として解釈されるのを防ぐエスケープ (CWE-78 対策)。
 *
 * cmd.exe には `/C` に渡された文字列全体が単一の引用符ペアで囲まれていると
 * その外側の引用符を剥がして中身を無引用のコマンドラインとして再解析する
 * 既知の挙動がある (https://qntm.org/cmd)。 単純に `"arg"` で囲むだけでは
 * 引数中に `&` 等が残っていればこの再解析で有効なコマンド区切りとして
 * 実行されてしまうため不十分。 ここでは cross-spawn が Windows shell 経由の
 * 引数エスケープに使うのと同じアルゴリズムを用いる: 引用符で囲んだ上で
 * 引用符自身を含む全メタ文字に `^` を前置する。 こうすると cmd.exe の
 * パーサは終始「無引用」モードのまま `^` エスケープを解決し、 最終的に
 * 元の引数を安全な二重引用符付きトークンとして子プロセスへ渡す。
 */
export function escapeCmdArg(arg: string): string {
  let out = String(arg);
  // 末尾のバックスラッシュ列の直後に引用符を置くと、 バックスラッシュが
  // 引用符のエスケープとして食われてしまうため先に倍化しておく。
  out = out.replace(/(\\*)"/g, '$1$1\\"');
  out = out.replace(/(\\*)$/, "$1$1");
  out = `"${out}"`;
  out = out.replace(/([()%!^"<>&|;,\s])/g, "^$1");
  return out;
}

/**
 * Pure: build the wt.exe argv for a spawn request. Useful for unit tests
 * that don't want to actually launch a window.
 *
 *   tab:    wt --window 0   new-tab [--title <t>] [-d <cwd>] cmd /d /s /c <launcher...> <provider> [args]
 *   window: wt --window new new-tab [--title <t>] [-d <cwd>] cmd /d /s /c <launcher...> <provider> [args]
 *
 * `launcher` は Lictor 起動トークン (既定 ["lictor"])。 テストは明示指定できる。
 */
export function buildWtArgs(req: SpawnRequest, launcher: string[] = ["lictor"]): string[] {
  const out: string[] = [];
  out.push("--window", req.mode === "window" ? "new" : "0");
  out.push("new-tab");
  if (req.title) out.push("--title", req.title);
  if (req.cwd) out.push("-d", req.cwd);
  // コマンドを 1 つの文字列に結合して `& exit 0` を末尾に付ける。
  // これにより lictor が非ゼロ終了してもcmd.exeは 0 で終了し、
  // Windows Terminal が「プロセスはコード 1 で終了しました」メッセージを
  // 表示してタブを残す挙動を防ぐ (closeOnExit: graceful の既定動作を回避)。
  // provider/args は外部入力 (spawn API 経由) になり得るため、 結合前に
  // 各トークンを escapeCmdArg でエスケープしコマンドインジェクションを防ぐ
  // (CWE-78; 継続 2 日目の critical 指摘対応)。
  const providerParts = [req.provider, ...(req.args ?? [])];
  const escapedCommand = [...launcher, ...providerParts].map(escapeCmdArg).join(" ");
  out.push("cmd.exe", "/d", "/s", "/c", escapedCommand + " & exit 0");
  return out;
}

/**
 * Pure: build the direct launcher argv used on macOS.
 *
 * Lictor creates the provider PTY itself, so it does not need Terminal.app or
 * an AppleScript shell command around it. Keeping every token as an argv item
 * also avoids introducing a POSIX-shell injection surface.
 */
export function buildDirectSpawnCommand(
  req: SpawnRequest,
  launcher: string[] = ["lictor"],
): string[] {
  return [...launcher, req.provider, ...(req.args ?? [])];
}

/** Quote one POSIX-shell argument without relying on an ambient shell. */
export function escapePosixArg(arg: string): string {
  return `'${String(arg).replace(/'/g, "'\\''")}'`;
}

export type MacSpawnMode = "terminal" | "direct";

/** macOS interactive spawn mode. Terminal.app is the safe, visible default. */
export function currentMacSpawnMode(env: NodeJS.ProcessEnv = process.env): MacSpawnMode {
  const raw = env.CONCORDIA_MAC_SPAWN?.trim();
  if (!raw) return "terminal";
  if (raw === "terminal" || raw === "direct") return raw;
  throw new Error('invalid CONCORDIA_MAC_SPAWN (expected "terminal" or "direct")');
}

/**
 * Pick the effective cwd for a spawn request:
 *
 *   1. body.cwd if the caller provided a non-empty string
 *   2. fallback to `defaultCwd` if it exists on disk
 *   3. undefined → spawner uses Concordia's own process.cwd()
 *
 * The "exists on disk" check on the fallback guards against env-var
 * typos that would otherwise propagate into wt.exe and fail there.
 */
export async function resolveSpawnCwd(
  requested: unknown,
  defaultCwd: string | undefined | null,
): Promise<string | undefined> {
  // 未展開の `${var}` を含む値は無効扱い (defaultCwd へフォールバック)。 テンプレの
  // default_cwd を展開し忘れた場合に "${target_repo}" がそのまま wt -d に渡って
  // spawn が落ちるのを防ぐ防御 (本来の展開は呼び出し側 substituteVars が行う)。
  if (typeof requested === "string" && requested.trim() && !requested.includes("${")) {
    return requested.trim();
  }
  const fallback = (defaultCwd ?? "").trim();
  if (!fallback) return undefined;
  try {
    if (!(await stat(fallback)).isDirectory()) return undefined;
  } catch {
    return undefined;
  }
  return fallback;
}

export function resolveCastraDefaultCwd(
  defaultCwd: string | undefined | null,
  env: NodeJS.ProcessEnv = process.env,
): string {
  const explicit = env.CONCORDIA_CASTRA_CWD?.trim();
  if (explicit) {
    const root = (defaultCwd ?? "").trim();
    return root && normalizePath(explicit) === normalizePath(root) ? "" : explicit;
  }
  // Castra/workspace root is a repository container, not a Session working
  // directory. Keep the legacy helper for API compatibility but never infer
  // a cwd from the workspace root.
  void defaultCwd;
  return "";
}

export async function resolveAgentHomeCwd(
  provider: SpawnProvider,
  requested: unknown,
  defaultCwd: string | undefined | null,
): Promise<string | undefined> {
  if (typeof requested === "string" && requested.trim()) {
    return resolveSpawnCwd(requested, defaultCwd);
  }
  void provider;
  // Missing project is an error at spawnSession. Never silently start in
  // Castra or Concordia's own process.cwd().
  return undefined;
}

/**
 * spawn child に渡してよい env key の prefix allowlist。
 * Concordia が自前で設定する LICTOR_* (例 LICTOR_LOCAL_MODEL) / CONCORDIA_* のみ。
 * これ以外 (NODE_OPTIONS / LD_PRELOAD / PATH 等) は一切通さない。
 */
const SPAWN_ENV_ALLOW_PREFIXES = ["LICTOR_", "CONCORDIA_"] as const;
// Claude's official thinking control is needed for Cc-owned delegation only.
// Keep this an exact allowlist entry instead of allowing the full CLAUDE_* family.
// 相談セッションは自動メモリを読まない (spec/feature/tech-consultation.md §6、 CC-CONSULT-INV-08)。
const SPAWN_ENV_ALLOWED_KEYS = new Set(["CLAUDE_CODE_DISABLE_THINKING", "CLAUDE_CODE_DISABLE_AUTO_MEMORY"]);

/** allowlist prefix の key だけを残す (CWE-78 env 注入対策、 pure)。 */
export function sanitizeSpawnEnv(
  reqEnv: Record<string, string> | undefined,
): Record<string, string> {
  if (!reqEnv) return {};
  const out: Record<string, string> = {};
  for (const [k, v] of Object.entries(reqEnv)) {
    if (typeof v !== "string") continue;
    if (SPAWN_ENV_ALLOWED_KEYS.has(k) || SPAWN_ENV_ALLOW_PREFIXES.some((p) => k.startsWith(p))) out[k] = v;
  }
  return out;
}

/**
 * Build the environment passed to an interactive child session.
 *
 * Revisor mutations belong to Concordia's deterministic service paths, never
 * an interactive LLM session. Strip both legacy Revisor credentials after
 * merging inherited and request env so no caller can opt a child back in.
 *
 * The service itself no longer reads either variable — the workflow token lives
 * in revisor_config (see pr/revisor-config.ts). These deletes stay as a guard
 * against a stale value in the operator's environment reaching a child.
 */
export function buildSessionSpawnEnvironment(
  req: SpawnRequest,
  inheritedEnv: NodeJS.ProcessEnv = process.env,
  spawnId: string = req.spawnId?.trim() || randomUUID(),
): NodeJS.ProcessEnv {
  const env: NodeJS.ProcessEnv = { ...inheritedEnv };
  // 別の起動向けの依頼文ファイルが Cc の環境に残っていても、 子へ渡すのは今回の指定だけ
  // (spec/feature/launch-brief-delivery.md §1)。
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() === LICTOR_INITIAL_PROMPT_FILE_ENV) delete env[key];
  }
  Object.assign(env, sanitizeSpawnEnv(req.env));
  if (req.gitHooksDirectory) applySessionGitHooks(env, req.gitHooksDirectory);
  // Windows treats environment variable names case-insensitively. Delete by
  // normalized name so a differently-cased inherited key cannot retain a
  // Revisor credential when this object is passed to the child process.
  for (const key of Object.keys(env)) {
    const normalized = key.toUpperCase();
    if (
      normalized === "CONCORDIA_REVISOR_WORKFLOW_TOKEN"
      || normalized === "CONCORDIA_REVISOR_TOKEN"
      || normalized === OWNER_STAMP_TOKEN_ENV
      || normalized === SESSION_SECRET_ENV
      || normalized === REMOTE_CALLER_TOKEN_ENV
      || normalized === WIDGET_CALLER_TOKEN_ENV
      || normalized === TENDENTIA_CALLER_TOKEN_ENV
    ) {
      delete env[key];
    }
  }
  const satellesSandboxEnv = currentSatellesSandboxEnv(req, inheritedEnv, spawnId);
  const satellesWslEnv = currentSatellesWslEnv(req.provider, inheritedEnv);
  const lictorCodexSandboxEnv = currentLictorCodexSandboxEnv(req, inheritedEnv, spawnId);
  // Windows environment-variable names are case-insensitive. Remove any
  // differently-cased inherited copy before adding the validated values. This
  // also prevents an ambient or request-supplied danger-full-access sandbox
  // from reaching a non-delegation child (req.env passes LICTOR_* keys).
  for (const key of Object.keys(env)) {
    const normalized = key.toUpperCase();
    if (
      normalized === "SATELLES_CODEX_SANDBOX"
      || normalized === LICTOR_CODEX_SANDBOX_ENV
      || Object.hasOwn(satellesWslEnv, normalized)
    ) delete env[key];
  }
  return {
    ...env,
    ...buildSpawnIdentityEnv(req, spawnId),
    ...currentConcordiaAddressEnv(),
    ...satellesSandboxEnv,
    ...satellesWslEnv,
    ...lictorCodexSandboxEnv,
  };
}

/** Environment additions Terminal.app must receive explicitly (it is not Cc's child). */
export function buildSpawnEnvDelta(
  req: SpawnRequest,
  spawnId: string = req.spawnId?.trim() || randomUUID(),
  inheritedEnv: NodeJS.ProcessEnv = process.env,
): Record<string, string> {
  const env: Record<string, string> = {
    ...sanitizeSpawnEnv(req.env),
    ...buildSpawnIdentityEnv(req, spawnId),
    ...currentConcordiaAddressEnv(),
  };
  if (req.gitHooksDirectory) {
    // The delta is exported into a Terminal.app shell that inherits the ambient
    // environment, so the hook entry must be appended after any GIT_CONFIG_*
    // pairs already present. Seeding the count from the delta alone would always
    // write index 0 and silently drop an existing operator git config entry.
    const seeded: NodeJS.ProcessEnv = { GIT_CONFIG_COUNT: inheritedEnv.GIT_CONFIG_COUNT, ...env };
    applySessionGitHooks(seeded, req.gitHooksDirectory);
    for (const [key, value] of Object.entries(seeded)) {
      if (typeof value === "string" && env[key] !== value) env[key] = value;
    }
  }
  for (const key of Object.keys(env)) {
    const normalized = key.toUpperCase();
    if (
      normalized === "CONCORDIA_REVISOR_WORKFLOW_TOKEN"
      || normalized === "CONCORDIA_REVISOR_TOKEN"
      || normalized === OWNER_STAMP_TOKEN_ENV
      || normalized === SESSION_SECRET_ENV
      || normalized === REMOTE_CALLER_TOKEN_ENV
      || normalized === WIDGET_CALLER_TOKEN_ENV
      || normalized === TENDENTIA_CALLER_TOKEN_ENV
      || normalized === LICTOR_CODEX_SANDBOX_ENV
    ) delete env[key];
  }
  return { ...env, ...currentLictorCodexSandboxEnv(req, inheritedEnv, spawnId) };
}

const POSIX_UNSAFE_RE = /[\0\r\n]/u;
const TERMINAL_TITLE_UNSAFE_RE = /[\u0000-\u001f\u007f]/u;
const POSIX_ENV_KEY_RE = /^[A-Za-z_][A-Za-z0-9_]*$/u;

function assertSafePosixToken(value: string, label: string): void {
  if (POSIX_UNSAFE_RE.test(value)) throw new Error(`unsafe character in ${label}`);
}

/** Build the shell command handed to Terminal.app through osascript argv. */
export function buildMacTerminalShellCommand(req: SpawnRequest, launcher: readonly string[] = ["lictor"], envDelta: Record<string, string> = {}): string {
  const parts: string[] = [];
  if (req.title) {
    assertSafePosixToken(req.title, "Terminal title");
    if (TERMINAL_TITLE_UNSAFE_RE.test(req.title)) throw new Error("unsafe control character in Terminal title");
    parts.push(`printf '\\033]0;%s\\007' ${escapePosixArg(req.title)}`);
  }
  if (req.cwd) {
    assertSafePosixToken(req.cwd, "cwd");
    parts.push(`cd ${escapePosixArg(req.cwd)}`);
  }
  const commandTokens = [...launcher, req.provider, ...(req.args ?? [])];
  for (const token of commandTokens) assertSafePosixToken(token, "Terminal spawn token");
  const assignments = Object.entries(envDelta).map(([key, value]) => {
    if (!POSIX_ENV_KEY_RE.test(key)) throw new Error(`invalid Terminal environment key: ${key}`);
    assertSafePosixToken(value, `Terminal environment value for ${key}`);
    return `${key}=${escapePosixArg(value)}`;
  });
  parts.push([assignments.length > 0 ? "env" : "", ...assignments, ...commandTokens.map(escapePosixArg)].filter(Boolean).join(" "));
  return parts.join(" && ");
}

/** AppleScript source stays fixed; command data is supplied as argv item 1. */
export function buildMacTerminalSpawnArgs(shellCommand: string): string[] {
  return ["-e", "on run argv", "-e", "tell application \"Terminal\" to do script (item 1 of argv)", "-e", "tell application \"Terminal\" to activate", "-e", "end run", shellCommand];
}

/**
 * Host-wide Codex access is reserved for trusted native delegation runs and
 * Cc-managed forum template sessions. The operator setting is inherited by
 * Concordia, but request env cannot set a SATELLES_* key; requiring the
 * internally supplied run marker to match the spawn identity (or the internal
 * forum flag) prevents other admin/ad-hoc Satelles spawns from inheriting the
 * elevated policy.
 */
function currentSatellesSandboxEnv(
  req: SpawnRequest,
  env: NodeJS.ProcessEnv,
  spawnId: string,
): Record<string, string> {
  if (req.provider !== "codex-sdk") return {};
  const configured = env.SATELLES_CODEX_SANDBOX?.trim();
  if (!configured) return {};
  if (configured !== "danger-full-access") return { SATELLES_CODEX_SANDBOX: configured };

  if (isTrustedCodexHostLaunch(req, spawnId) && currentSatellesCodexRuntime(env) === "native") {
    return { SATELLES_CODEX_SANDBOX: "danger-full-access" };
  }
  return { SATELLES_CODEX_SANDBOX: "workspace-write" };
}

/** Lictor が読む terminal Codex の sandbox 指定 (Lictor `codex-launch-policy.ts`)。 */
export const LICTOR_CODEX_SANDBOX_ENV = "LICTOR_CODEX_SANDBOX";

/**
 * A delegation run whose internally supplied run id matches the spawn identity,
 * or a Cc-managed forum template launch. Request env cannot forge either.
 * 委託 run は持ち主本人の直接の操作 (origin=self) で起動したものだけ。無人・他人起点の run へ
 * 操作者の danger-full-access を渡さない (spec/feature/personal-contract-auto-stop.md)。
 */
function isTrustedCodexHostLaunch(req: SpawnRequest, spawnId: string): boolean {
  const runId = req.env?.CONCORDIA_DELEGATION_RUN_ID?.trim();
  const isDelegationRun = Boolean(runId && runId === spawnId) && req.origin === "self";
  return isDelegationRun || req.forumSessionHostAccess === true;
}

/**
 * Terminal Codex (`codex` via Lictor) on Windows cannot prepare its shell
 * sandbox under workspace-write / read-only ("setup refresh had errors") and
 * falls back to the node_repl MCP, which never receives LICTOR_PORT. Trusted
 * launches therefore get the operator's host-access sandbox (the same
 * `SATELLES_CODEX_SANDBOX=danger-full-access` setting Satelles used), and Lictor
 * also disables node_repl for them. Other launches keep the user's Codex config.
 */
function currentLictorCodexSandboxEnv(
  req: SpawnRequest,
  env: NodeJS.ProcessEnv,
  spawnId: string,
): Record<string, string> {
  if (req.provider !== "codex") return {};
  if (env.SATELLES_CODEX_SANDBOX?.trim() !== "danger-full-access") return {};
  if (!isTrustedCodexHostLaunch(req, spawnId)) return {};
  return { [LICTOR_CODEX_SANDBOX_ENV]: "danger-full-access" };
}

/**
 * `codex-sdk` (Satelles) provider かつ runtime=wsl のときだけ、 Satelles が読む
 * `SATELLES_CODEX_RUNTIME` / `SATELLES_WSL_DISTRO` / `SATELLES_WSL_USER` /
 * `SATELLES_WSL_CODEX_BINARY` を子 env に明示注入する (pure)。
 *
 * `sanitizeSpawnEnv` の allowlist prefix (`LICTOR_`/`CONCORDIA_`) には乗らない
 * キー名なので、 req.env を経由させず buildSessionSpawnEnvironment がここで直接
 * 合成する。 既定 (runtime=native) や他 provider (claude/codex/gemini 等) では
 * 何も返さない = 既存の spawn env を 1 バイトも変えない後方互換を保つ。
 */
function currentSatellesWslEnv(
  provider: SpawnProvider,
  env: NodeJS.ProcessEnv,
): Record<string, string> {
  if (provider !== "codex-sdk") return {};
  if (currentSatellesCodexRuntime(env) !== "wsl") return {};
  return {
    SATELLES_CODEX_RUNTIME: "wsl",
    SATELLES_WSL_DISTRO: currentSatellesWslDistro(env),
    SATELLES_WSL_USER: currentSatellesWslUser(env),
    SATELLES_WSL_CODEX_BINARY: currentSatellesWslCodexBinary(env),
  };
}

export async function validateCwd(cwd: string | undefined): Promise<string | null> {
  if (!cwd) return null;
  try {
    if (!(await pathExists(cwd))) return `cwd does not exist: ${cwd}`;
    if (!(await stat(cwd)).isDirectory()) return `cwd is not a directory: ${cwd}`;
    return null;
  } catch (err) {
    return `cwd check failed: ${(err as Error).message}`;
  }
}

/**
 * Central three-out guard: every launcher path eventually calls spawnSession,
 * so an omitted cwd is rejected in one place.
 *
 * Using the workspace root (Castra) itself as a Session cwd is intentionally
 * ALLOWED: cross-repo / coordination sessions legitimately start there (see
 * conflict-scope.ts's "umbrella" handling, which already assumes root-cwd
 * sessions are normal). Blocking it here treated Castra as an off-limits
 * competitor rather than guarding the actual risk — destructive git
 * operations against Castra's own working tree (commit / push / checkout /
 * reset, etc.), not the choice of cwd. That risk is guarded separately:
 * session-work-policy.ts injects a fail-closed advisory into every Session
 * warning against destructive git ops on Castra, on top of the org-wide
 * branch→PR / no-direct-main-push convention (CLAUDE.md).
 */
export function validateProjectCwd(
  cwd: string | undefined,
  workspaceRoots: readonly string[] = currentWorkspaceRoots(),
): string | null {
  const value = cwd?.trim();
  if (!value) return "project cwd is required; select a project before spawning a Session";
  // Kept for signature stability / a potential future Castra-operation guard;
  // no longer used to reject workspace-root cwds (see comment above).
  void workspaceRoots;
  return null;
}

function currentWorkspaceRoots(): string[] {
  if (workspaceRootsResolver) {
    try {
      return workspaceRootsResolver();
    } catch {
      // Fall through to process env so a transient AdminState read cannot
      // disable the safety boundary.
    }
  }
  return readConfiguredWorkspaceRoots();
}

function normalizePath(value: string): string {
  return resolvePath(value).replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
}

/**
 * Pure: codex-sdk (Satelles) の argv を組み立てる。
 * 委託 (CONCORDIA_DELEGATION_PROMPT_FILE がある) は one-shot `run`、
 * それ以外の対話 spawn は常駐 `serve`。 prompt 自体は env 契約で渡るので
 * argv には現れない。 model / effort は resolveDelegationSpawn /
 * resolveDelegationRuntimeArgs が `--model` / `--effort` として req.args に積む。
 */
export function buildSatellesArgs(req: SpawnRequest, launcher: string[] = ["satelles"]): string[] {
  const subcommand = req.env?.CONCORDIA_DELEGATION_PROMPT_FILE ? "run" : "serve";
  return [...launcher, subcommand, ...(req.args ?? [])];
}

/**
 * Pure: headless spawn を Windows の cmd.exe 経由で起動するときの argv。
 *
 * wt.exe 経路 (buildWtArgs) と同じく全トークンを escapeCmdArg で無害化してから
 * 1 本のコマンドラインに結合する。 理由は 2 つ:
 *
 *  1. CWE-78: `/v1/spawn` の `args` は外部入力として子のコマンドラインへ届く。
 *     denylist は `(` `)` `,` `;` 等 cmd.exe のトークン分割文字を素通しするので、
 *     経路ごとに別ロジックを持たず wt.exe 経路と同じエスケープに揃える。
 *  2. libuv 既定のクォート (arg に空白があれば `"` で囲む) は cmd.exe の `/s`
 *     (先頭が引用符ならコマンドライン全体の先頭と末尾の引用符を剥がす) と噛み合わず、
 *     空白を含む launcher パス — `CONCORDIA_SATELLES_LAUNCHER` で dev checkout を
 *     指す想定の主用途 — で起動が壊れる。 escapeCmdArg の出力は `^"` 始まりなので
 *     `/s` の剥がし条件に触れない。
 *
 * 呼び出し側は `windowsVerbatimArguments: true` で渡すこと (Node に再クォートさせない)。
 */
export function buildHeadlessCmdArgs(tokens: readonly string[]): string[] {
  return ["/d", "/s", "/c", tokens.map(escapeCmdArg).join(" ")];
}

function spawnHeadlessSession(req: SpawnRequest): SpawnResult {
  const tokens = buildSatellesArgs(req, currentSatellesLauncher());
  for (const token of tokens) {
    if (HEADLESS_ARG_UNSAFE_RE.test(token)) {
      return { ok: false, error: `unsafe character in headless spawn token: ${token.slice(0, 40)}` };
    }
  }
  let env: NodeJS.ProcessEnv;
  try {
    env = buildSessionSpawnEnvironment(req);
  } catch (err) {
    const msg = `satelles spawn env invalid: ${(err as Error).message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
    return { ok: false, error: msg };
  }
  const isWindows = process.platform === "win32";
  const file = isWindows ? process.env.ComSpec ?? "cmd.exe" : tokens[0]!;
  const args = isWindows ? buildHeadlessCmdArgs(tokens) : tokens.slice(1);
  let child: ReturnType<typeof spawn>;
  try {
    // detached + stdio "ignore" — 親 (Concordia) の stdio を継承させない
    // (detached inherit は Excubitor EBADF ループの実害があった構成)。
    child = spawn(file, args, {
      detached: true,
      stdio: "ignore",
      cwd: req.cwd,
      env,
      windowsHide: true,
      // buildHeadlessCmdArgs が既にエスケープ済み。 Node に再クォートさせると
      // `/s` の引用符剥がしと干渉する (POSIX では無視される)。
      windowsVerbatimArguments: isWindows,
    });
  } catch (err) {
    const msg = `satelles spawn failed: ${(err as Error).message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
    return { ok: false, error: msg };
  }
  child.on("error", (err) => {
    const msg = `satelles spawn error: ${err.message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
  });
  try {
    child.unref();
  } catch {
    // best-effort
  }
  return { ok: true, command: tokens, pid: child.pid ?? null };
}

function spawnDirectSession(req: SpawnRequest, launcher: string[]): SpawnResult {
  const command = buildDirectSpawnCommand(req, launcher);
  const [file, ...args] = command;
  if (!file) return { ok: false, error: "Lictor launcher is empty" };

  const env = buildSessionSpawnEnvironment(req);
  let child: ReturnType<typeof spawn>;
  try {
    child = spawn(file, args, {
      detached: true,
      stdio: "ignore",
      cwd: req.cwd,
      env,
      windowsHide: true,
    });
  } catch (err) {
    const msg = `direct spawn failed: ${(err as Error).message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
    return { ok: false, error: msg };
  }
  child.on("error", (err) => {
    const msg = `direct spawn error: ${err.message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
  });
  try {
    child.unref();
  } catch {
    // best-effort
  }
  return { ok: true, command, pid: child.pid ?? null };
}

function spawnMacTerminalSession(req: SpawnRequest, launcher: string[]): SpawnResult {
  let args: string[];
  try {
    args = buildMacTerminalSpawnArgs(buildMacTerminalShellCommand(req, launcher, buildSpawnEnvDelta(req)));
  } catch (err) {
    const msg = `Terminal.app spawn command invalid: ${(err as Error).message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
    return { ok: false, error: msg };
  }
  let child: ReturnType<typeof spawn>;
  try {
    // Terminal's do script always opens a new window; mode:"tab" is intentionally rounded.
    child = spawn("osascript", args, { detached: true, stdio: "ignore" });
  } catch (err) {
    const msg = `Terminal.app spawn failed: ${(err as Error).message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
    return { ok: false, error: msg };
  }
  child.on("error", (err) => {
    const msg = `Terminal.app spawn error: ${err.message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
  });
  try { child.unref(); } catch { /* best-effort */ }
  // The final argv item contains the complete shell command, including the
  // explicitly injected environment. Do not persist or return it through the
  // spawn APIs because request env may contain credentials.
  return {
    ok: true,
    command: ["osascript", ...args.slice(0, -1), "<Terminal.app shell command redacted>"],
    pid: child.pid ?? null,
  };
}

export async function spawnSession(req: SpawnRequest): Promise<SpawnResult> {
  // 起点は必須。型をすり抜けた未指定 (JS からの呼び出し・古い記録) は other として断る (fail-closed)。
  const refusal = personalContractLaunchRefusal(req.origin ?? "other", req.personalProduct);
  if (refusal) return { ok: false, error: refusal };
  const isHeadless = HEADLESS_SPAWN_PROVIDERS.has(req.provider);
  if (!isHeadless && !isInteractiveSpawnPlatformSupported()) {
    return { ok: false, error: "interactive spawn currently requires Windows or macOS" };
  }
  const projectCwdErr = validateProjectCwd(req.cwd);
  if (projectCwdErr) return { ok: false, error: projectCwdErr };
  const cwdErr = await validateCwd(req.cwd);
  if (cwdErr) return { ok: false, error: cwdErr };
  try {
    req = { ...req, args: await withInternalAgentSettings(req.provider, req.args) };
    req = { ...req, gitHooksDirectory: await prepareSessionGitHooks() };
  } catch {
    return { ok: false, error: "Session hook preparation failed" };
  }
  if (isHeadless) return spawnHeadlessSession(req);
  const launcher = await currentLictorLauncher();
  if (process.platform === "darwin") {
    try {
      return currentMacSpawnMode() === "direct" ? spawnDirectSession(req, launcher) : spawnMacTerminalSession(req, launcher);
    } catch (err) {
      return { ok: false, error: `macOS spawn mode invalid: ${(err as Error).message}` };
    }
  }

  const args = buildWtArgs(req, launcher);
  // CWE-78 対策: 外部入力 env を子プロセスへ素通ししない。 公開 spawn API は env を
  // 受け取らない (HTTP ハンドラ側で破棄) ようにしたうえで、 ここでも防御的に
  // Concordia 自身が設定する allowlist key (LICTOR_* / CONCORDIA_*) のみ通す。
  // NODE_OPTIONS / LD_PRELOAD / PATH 等の loader 系を注入されると lictor 経由 Node の
  // 任意コード実行に至るため、 prefix allowlist でそれらを構造的に排除する。
  // CONCORDIA_HOST / CONCORDIA_PORT は最後に Concordia 自身の listen アドレスで上書きし、
  // ambient env の継承に頼らず spawning Concordia を必ず指すようにする。
  // A malformed ambient GIT_CONFIG_COUNT makes the Git hook injection throw. Keep
  // that fail-closed, but return it as a result so a bad operator environment
  // cannot escape spawnSession as an exception (see the wt.exe note below).
  let env: NodeJS.ProcessEnv;
  try {
    env = buildSessionSpawnEnvironment(req);
  } catch (err) {
    const msg = `spawn environment invalid: ${(err as Error).message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
    return { ok: false, error: msg };
  }
  // spawn の失敗 (ENOENT / EACCES / EMFILE 等) は非同期の `error` イベントで届く。
  // リスナーが無いと uncaughtException として Concordia 本体を巻き込むため、
  // 同期 throw と合わせて必ず捕捉する (spawn 自体は成功扱いで返っているので
  // ここでは報告のみ — セッション登録が来ないことで spawn 失敗は観測できる)。
  let child: ReturnType<typeof spawn>;
  try {
    child = spawn("wt.exe", args, {
      detached: true,
      stdio: "ignore",
      env,
      windowsHide: false,
    });
  } catch (err) {
    const msg = `wt.exe spawn failed: ${(err as Error).message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
    return { ok: false, error: msg };
  }
  child.on("error", (err) => {
    const msg = `wt.exe spawn error: ${err.message}`;
    log.error({ err }, msg);
    reportError("spawner", msg, { provider: req.provider, cwd: req.cwd });
  });
  try {
    child.unref();
  } catch {
    // best-effort
  }
  return { ok: true, command: ["wt.exe", ...args], pid: child.pid ?? null };
}
