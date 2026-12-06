/**
 * Concordia 自身のワンショット推論を「別アカウント」(組織名義の API キー) に固定する判定 (純関数)。
 *
 * 方針 (別アカウント方針レビュー 2026-12-05 §3・§4):
 * - Concordia 自身の推論は組織名義の API キーで動かす。 キーが無ければ起動しない (fail-closed)。
 *   その PC の CLI ログイン (個人契約) や OAuth トークンへ落とさない。
 * - Claude は `--bare` で起動する。 bare は OAuth 資格情報・keychain を読まず、 認証は `ANTHROPIC_API_KEY` だけになる。
 *   ただし bare でも設定ファイルは読まれ、 設定の `env` は起動時の env を上書きする。 そこで
 *   - `CLAUDE_CONFIG_DIR` を Concordia が起動ごとに作る空のフォルダにする (利用者の ~/.claude を読ませない)
 *   - `--setting-sources ""` で user / project / local の設定ファイルを読ませない (作業先リポジトリの .claude を含む)
 *   - `--settings` で接続先・ベアラートークン・他クラウド切り替えの env を空に固定する
 *   - `CLAUDE_CODE_SUBPROCESS_ENV_SCRUB=1` で子の Bash などへ資格情報の env を渡させない
 * - キーは起動ごとに子プロセスの env へだけ入れる。 親の `ANTHROPIC_*` / `CLAUDE_*` は許可したもの以外を渡さない。
 * - Codex は起動ごとに空の `CODEX_HOME` を作り `CODEX_API_KEY` を渡す (個人の auth.json を読ませない)。
 *
 * env の読み出しは separate-account-key.ts (adapter)、 起動は separate-account-spawn.ts (adapter) が持つ。
 * ここはキーの値を受け取って引数と env を組み立てるだけで、 キーをログ・戻り値の文言に出さない。
 * 管理者が置く managed 設定 (forceLoginMethod・apiKeyHelper・env など) はこの方法では外せない (spec §3.3)。
 *
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT)
 */

/** Concordia プロセスが読む、 別アカウントの Anthropic API キーの env 名 (Excubitor の Vault から注入する)。 */
export const SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV = "CONCORDIA_ANTHROPIC_API_KEY";
/** Concordia プロセスが読む、 別アカウントの OpenAI API キーの env 名 (Codex のワンショット用)。 */
export const SEPARATE_ACCOUNT_OPENAI_KEY_ENV = "CONCORDIA_OPENAI_API_KEY";

/** 失敗理由の機械可読な識別子 (stderr の先頭に付ける)。 */
export const SEPARATE_ACCOUNT_UNCONFIGURED = "separate_account_unconfigured";

export type SeparateAccountProvider = "claude" | "codex";

/** 利用者・運用者に見せる停止理由。 キーの値は含めない。 */
export function separateAccountUnconfiguredMessage(provider: SeparateAccountProvider): string {
  const envName = provider === "claude" ? SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV : SEPARATE_ACCOUNT_OPENAI_KEY_ENV;
  const vendor = provider === "claude" ? "Anthropic" : "OpenAI";
  return `${SEPARATE_ACCOUNT_UNCONFIGURED}: Concordia の別アカウント (組織名義の ${vendor} API キー) が未設定のため、`
    + `AI の処理を止めました。 個人のログインでは動かしません。 運用者が ${envName} を設定してください。`;
}

/** 結果の stderr が「別アカウント未設定で停止」か。 */
export function isSeparateAccountUnconfigured(stderr: string | null | undefined): boolean {
  return typeof stderr === "string" && stderr.startsWith(SEPARATE_ACCOUNT_UNCONFIGURED);
}

/** 親の env から子へ引き継いでよい `CLAUDE_*` (認証と関係しないもの)。 */
const ALLOWED_CLAUDE_ENV: ReadonlySet<string> = new Set(["CLAUDE_CODE_GIT_BASH_PATH"]);

/**
 * 子へ渡さない env (許可リスト方式)。 `ANTHROPIC_*` と `CLAUDE_*` は ALLOWED_CLAUDE_ENV 以外を丸ごと除き、
 * 必要なもの (キー・設定フォルダなど) はこのモジュールが入れ直す。 ほかに Codex / OpenAI の資格情報、
 * Bedrock のベアラートークン、 入れ子の Claude Code の印、 Concordia 自身のキーの env 名を除く。
 */
function isBlockedEnv(key: string): boolean {
  const upper = key.toUpperCase();
  if (ALLOWED_CLAUDE_ENV.has(upper)) return false;
  return /^(ANTHROPIC_|CLAUDE_|OPENAI_|CODEX_)/.test(upper)
    || upper === "CLAUDECODE"
    || upper === "AWS_BEARER_TOKEN_BEDROCK"
    || upper === SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV
    || upper === SEPARATE_ACCOUNT_OPENAI_KEY_ENV;
}

/** 認証に関わる env を取り除いた写し (元は書き換えない)。 */
export function withoutAuthEnv(source: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const env: NodeJS.ProcessEnv = {};
  for (const [key, value] of Object.entries(source)) {
    if (!isBlockedEnv(key)) env[key] = value;
  }
  return env;
}

/** キーとして使える値 (前後の空白は落とす。 空・空白入りは null)。 */
export function usableSeparateAccountKey(apiKey: string | null | undefined): string | null {
  const trimmed = apiKey?.trim();
  if (!trimmed || /\s/.test(trimmed)) return null;
  return trimmed;
}

/** `--settings` で固定する env。 設定ファイル由来の接続先・トークン・他クラウド切り替えを空にする。 */
export const PINNED_CLAUDE_SETTINGS = JSON.stringify({
  env: {
    ANTHROPIC_BASE_URL: "",
    ANTHROPIC_AUTH_TOKEN: "",
    CLAUDE_CODE_USE_BEDROCK: "",
    CLAUDE_CODE_USE_VERTEX: "",
    CLAUDE_CODE_USE_FOUNDRY: "",
  },
});

/** `-p` の直後に入れる引数。 設定ファイルを読まず、 会話をディスクに残さない。 */
export const SEPARATE_ACCOUNT_CLAUDE_ARGS: readonly string[] = Object.freeze([
  "--bare",
  "--no-session-persistence",
  "--setting-sources", "",
  "--settings", PINNED_CLAUDE_SETTINGS,
]);

export type SeparateAccountUnconfigured = { ok: false; reason: typeof SEPARATE_ACCOUNT_UNCONFIGURED; message: string };

export type SeparateAccountLaunch =
  | { ok: true; args: string[]; env: NodeJS.ProcessEnv }
  | SeparateAccountUnconfigured;

function unconfigured(provider: SeparateAccountProvider): SeparateAccountUnconfigured {
  return { ok: false, reason: SEPARATE_ACCOUNT_UNCONFIGURED, message: separateAccountUnconfiguredMessage(provider) };
}

/**
 * `claude -p` を別アカウントで起動する引数と env。
 * - args は `-p` を含む claude の引数 (起動先の前置き引数は含めない)。 SEPARATE_ACCOUNT_CLAUDE_ARGS を `-p` の直後に入れる。
 * - env は認証系を除いたうえで `ANTHROPIC_API_KEY`・`CLAUDE_CONFIG_DIR`・`CLAUDE_CODE_SUBPROCESS_ENV_SCRUB` だけを入れる。
 * - configDir は Concordia が起動ごとに作る空のフォルダ。
 */
export function separateAccountClaudeLaunch(input: {
  apiKey: string | null | undefined;
  args: readonly string[];
  env: NodeJS.ProcessEnv;
  configDir: string;
}): SeparateAccountLaunch {
  const key = usableSeparateAccountKey(input.apiKey);
  if (!key) return unconfigured("claude");
  const args = input.args.filter((arg) => arg !== "--bare");
  const print = args.findIndex((arg) => arg === "-p" || arg === "--print");
  args.splice(print < 0 ? 0 : print + 1, 0, ...SEPARATE_ACCOUNT_CLAUDE_ARGS);
  return {
    ok: true,
    args,
    env: {
      ...withoutAuthEnv(input.env),
      CLAUDE_CONFIG_DIR: input.configDir,
      CLAUDE_CODE_SUBPROCESS_ENV_SCRUB: "1",
      ANTHROPIC_API_KEY: key,
    },
  };
}

/** `codex exec` の直後に入れる引数。 資格情報を OS の保管庫ではなく (空の) CODEX_HOME のファイルだけで扱わせる。 */
export const SEPARATE_ACCOUNT_CODEX_ARGS: readonly string[] = Object.freeze(["-c", 'cli_auth_credentials_store="file"']);

/**
 * `codex exec` を別アカウントで起動する引数と env。 `codexHome` は起動ごとに作る空のフォルダ
 * (個人の ~/.codex/auth.json を読ませない)。 キーは `CODEX_API_KEY` で渡す。
 */
export function separateAccountCodexLaunch(input: {
  apiKey: string | null | undefined;
  args: readonly string[];
  env: NodeJS.ProcessEnv;
  codexHome: string;
}): SeparateAccountLaunch {
  const key = usableSeparateAccountKey(input.apiKey);
  if (!key) return unconfigured("codex");
  const args = [...input.args];
  const exec = args.indexOf("exec");
  args.splice(exec < 0 ? 0 : exec + 1, 0, ...SEPARATE_ACCOUNT_CODEX_ARGS);
  return { ok: true, args, env: { ...withoutAuthEnv(input.env), CODEX_HOME: input.codexHome, CODEX_API_KEY: key } };
}

const REDACTED = "[redacted]";

/**
 * 出力・台帳へ渡す文字列からキーを伏せる。 渡されたキーの値と、 `sk-` で始まる API キーらしい並び
 * (CLI が一部を伏せて出す `sk-inval***test` の形を含む) を置き換える。
 */
export function redactSecrets(text: string, secrets: readonly (string | null | undefined)[] = []): string {
  let out = text;
  for (const secret of secrets) {
    if (secret && secret.length >= 8) out = out.split(secret).join(REDACTED);
  }
  return out.replace(/\bsk-[A-Za-z0-9_*.-]{4,}/g, `sk-${REDACTED}`);
}
