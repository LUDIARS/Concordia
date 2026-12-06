/**
 * 別アカウントの API キーを Concordia プロセスの env から読む (adapter)。
 *
 * - キーは Excubitor の Vault から `CONCORDIA_ANTHROPIC_API_KEY` / `CONCORDIA_OPENAI_API_KEY` で注入される前提。
 * - 最初に読んだ時点でプロセスの env から外し、 以後はこのモジュールの中だけに持つ。 Concordia が起動する
 *   他の子プロセス (対話セッション、 git、 PowerShell など) へキーが引き継がれないようにするため。
 *   各プロセスの入口で sealSeparateAccountKeys() を呼び、 何かを起動する前に外す。
 * - 値はログ・戻り値の文言に出さない。
 *
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT)
 */
import { SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV, SEPARATE_ACCOUNT_OPENAI_KEY_ENV } from "./separate-account-auth.js";

interface SealedKeys {
  anthropic: string | null;
  openai: string | null;
}

let sealed: SealedKeys | null = null;

function take(env: NodeJS.ProcessEnv, name: string): string | null {
  const value = env[name]?.trim() || null;
  delete env[name];
  return value;
}

/**
 * プロセスの env から別アカウントのキーを読み取り、 env からは外す。 何度呼んでもよい。
 * 先に読んだ値を優先し、 まだ無い (null の) キーだけを後から読んだ値で埋める (起動の先頭で外し、
 * .env を読み込んだあとにもう一度呼ぶ使い方のため)。 env に現れた値は毎回外す。
 */
export function sealSeparateAccountKeys(env: NodeJS.ProcessEnv = process.env): void {
  const anthropic = take(env, SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV);
  const openai = take(env, SEPARATE_ACCOUNT_OPENAI_KEY_ENV);
  sealed = { anthropic: sealed?.anthropic ?? anthropic, openai: sealed?.openai ?? openai };
}

/** 別アカウントの Anthropic API キー。 未設定なら null。 */
export function separateAccountAnthropicKey(): string | null {
  sealSeparateAccountKeys();
  return sealed!.anthropic;
}

/** 別アカウントの OpenAI API キー (Codex のワンショット用)。 未設定なら null。 */
export function separateAccountOpenAiKey(): string | null {
  sealSeparateAccountKeys();
  return sealed!.openai;
}

/** 別アカウントのキーが設定されているか (値は返さない。 実行先の選択に使う)。 */
export function separateAccountKeyPresence(): { anthropic: boolean; openai: boolean } {
  sealSeparateAccountKeys();
  return { anthropic: sealed!.anthropic !== null, openai: sealed!.openai !== null };
}

/**
 * 設定ページの解決に重ねる env。 キーは env から外してあるので、 設定済みのキーの env 名にだけ
 * 値の代わりの印を入れる (secret の項目は「設定済みか」の真偽しか返さないので、 印も表に出ない)。
 */
export function separateAccountKeyPresenceEnv(): NodeJS.ProcessEnv {
  const presence = separateAccountKeyPresence();
  return {
    ...(presence.anthropic ? { [SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV]: "configured" } : {}),
    ...(presence.openai ? { [SEPARATE_ACCOUNT_OPENAI_KEY_ENV]: "configured" } : {}),
  };
}

/** テスト用: 読み取り済みの状態を捨てる。 */
export function resetSeparateAccountKeysForTest(): void {
  sealed = null;
}
