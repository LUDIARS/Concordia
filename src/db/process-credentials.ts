/**
 * DB と KVS の資格情報 (接続 URL と KVS の HMAC の鍵) をプロセスの入口で env から外して預かる
 * (spec/design/db-port.md §17.2、 spec/feature/kvs-signals.md の SPEC-CC-KVS-CREDENTIALS)。
 *
 * - Excubitor は Vault から、 サービスごとに要るものだけを env で渡す (配り先の表は credential-distribution.ts)。
 * - Concordia が起動する子のプロセス (AI のセッション・道具・git) は process.env を受け継ぐので、 入口
 *   (子を起こす前) で `adoptProcessCredentials` を呼び、 値を env から消してこのモジュールの中にだけ持つ。
 *   外しておけば、 子へ渡るのは「渡すと決めた所」だけになる。
 * - 値は列挙・JSON・ログに出さない。 名前と有無だけを返す口 (`heldCredentialNames`) を持つ。
 *
 * SRP: 資格情報を env から外して預かり、 名前で返すことだけ。 どれを使うかは db-target.ts と kvs-target.ts。
 */

/** 本体・worker・別の保管庫を開くプロセスが書き込みに使う Postgres の URL。 */
export const DB_URL_ENV = "CONCORDIA_DATABASE_URL";
/** 読むだけのプロセスが使う、 読み取り専用のロールの Postgres の URL。 */
export const DB_READONLY_URL_ENV = "CONCORDIA_DATABASE_READONLY_URL";
/** KVS (garnet-app の `concordia` ユーザー) の URL。 */
export const KVS_URL_ENV = "CONCORDIA_KVS_URL";
/** KVS に置く人ごとのキーの HMAC の鍵 (base64、 32 バイト以上。 管制ごと)。 */
export const KVS_HMAC_KEY_ENV = "CONCORDIA_KVS_HMAC_KEY";

export const PROCESS_CREDENTIAL_ENV = Object.freeze([DB_URL_ENV, DB_READONLY_URL_ENV, KVS_URL_ENV, KVS_HMAC_KEY_ENV] as const);
export type ProcessCredentialName = (typeof PROCESS_CREDENTIAL_ENV)[number];

function keysNamed(env: NodeJS.ProcessEnv, name: string): string[] {
  // Windows の環境変数は大文字小文字を区別しないので、 写しの env でも区別せずに探す。
  return Object.keys(env).filter((key) => key.toUpperCase() === name);
}

function nonEmpty(value: string | undefined): string | null {
  return typeof value === "string" && value.trim() !== "" ? value : null;
}

/** 預かり所。 プロセスに 1 つ (下の関数が使う)。 テストは別の預かり所を作って使う。 */
export class ProcessCredentialHolder {
  readonly #held = new Map<ProcessCredentialName, string>();

  /**
   * 資格情報を env から外して預かる。 入口で 1 回呼ぶ (何度呼んでもよい。 env に新しい値があれば置き換える)。
   * 外した名前を返す (値は返さない)。
   */
  adopt(env: NodeJS.ProcessEnv): ProcessCredentialName[] {
    const adopted: ProcessCredentialName[] = [];
    for (const name of PROCESS_CREDENTIAL_ENV) {
      for (const key of keysNamed(env, name)) {
        const value = nonEmpty(env[key]);
        if (value !== null) {
          this.#held.set(name, value);
          adopted.push(name);
        }
        delete env[key];
      }
    }
    return adopted;
  }

  /**
   * 名前の値。 `liveEnv` (既定は process.env) が渡されたら、 まだ残っていれば外して預かってから返す。 ほかの env (写し) なら
   * その中の値だけを読む (預かった値を混ぜない)。
   */
  get(name: ProcessCredentialName, env: NodeJS.ProcessEnv, liveEnv: NodeJS.ProcessEnv = process.env): string | null {
    if (env !== liveEnv) {
      for (const key of keysNamed(env, name)) {
        const value = nonEmpty(env[key]);
        if (value !== null) return value;
      }
      return null;
    }
    if (keysNamed(env, name).length > 0) this.adopt(env);
    return this.#held.get(name) ?? null;
  }

  /** 預かっている資格情報の名前 (値は返さない。 起動のログ用)。 */
  names(): ProcessCredentialName[] {
    return PROCESS_CREDENTIAL_ENV.filter((name) => this.#held.has(name));
  }

  toJSON(): string {
    return "ProcessCredentialHolder";
  }
}

const processHolder = new ProcessCredentialHolder();

/** 資格情報を env から外してプロセスの預かり所に預ける (入口で呼ぶ)。 */
export function adoptProcessCredentials(env: NodeJS.ProcessEnv = process.env): ProcessCredentialName[] {
  return processHolder.adopt(env);
}

/** 名前の値 (process.env ならプロセスの預かり所から、 写しの env ならその中から)。 */
export function processCredential(name: ProcessCredentialName, env: NodeJS.ProcessEnv = process.env): string | null {
  return processHolder.get(name, env);
}

/** 預かっている資格情報の名前 (値は返さない。 起動のログ用)。 */
export function heldCredentialNames(): ProcessCredentialName[] {
  return processHolder.names();
}
