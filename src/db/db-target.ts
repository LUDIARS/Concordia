/**
 * Concordia の DB をどの実装で開くか (spec/design/db-port.md §15.2)。
 *
 * - 既定は SQLite (`CONCORDIA_DB_PATH`)。 Postgres への切り替え (移行の C-12) までは本番もこれ。
 * - `CONCORDIA_DB_BACKEND=postgres` で Postgres を使う。 接続 URL は `CONCORDIA_DATABASE_URL`
 *   (Excubitor が Vault から Concordia のサービスにだけ渡す)。 URL が無ければ SQLite へ戻さずに止める。
 *
 * 接続 URL はパスワードを含む。 最初に読んだときに process.env から外して、 このファイルの中に預かる
 * (Concordia が起動する子のプロセス (AI のセッション・道具) は process.env を受け継ぐので、 そこへ渡さない)。
 * 目標 (target) の外へも出さない: 列挙できる項目にも、 JSON にも、 inspect の表示にも出ない。
 *
 * Postgres を選んでも `CONCORDIA_DB_PATH` は置き場の基準として使い続ける (別の保管庫・意思決定の記録の
 * SQLite・ログの書庫の置き場は、 そのパスのディレクトリから決める)。
 *
 * SRP: 実装の選び方と、 接続 URL を預かることだけ。
 */

export const DB_BACKEND_ENV = "CONCORDIA_DB_BACKEND";
export const DB_URL_ENV = "CONCORDIA_DATABASE_URL";

export interface SqliteTarget {
  readonly kind: "sqlite";
}

export const SQLITE_TARGET: SqliteTarget = Object.freeze({ kind: "sqlite" });

export class PostgresTarget {
  readonly #url: string;

  constructor(url: string) {
    if (typeof url !== "string" || url.trim() === "") throw new Error("A Postgres target needs a connection URL.");
    this.#url = url;
    Object.freeze(this);
  }

  get kind(): "postgres" {
    return "postgres";
  }

  /** 接続 URL。 driver へ渡すときだけ読む。 */
  connectionUrl(): string {
    return this.#url;
  }

  toJSON(): { kind: "postgres" } {
    return { kind: "postgres" };
  }

  toString(): string {
    return "[PostgresTarget]";
  }

  [Symbol.for("nodejs.util.inspect.custom")](): string {
    return "PostgresTarget { kind: 'postgres' }";
  }
}

export type DbTarget = SqliteTarget | PostgresTarget;

let heldUrl: string | null = null;

/**
 * 接続 URL を process.env から外して預かる。 2 回目からは預かった値を返す。 渡された env が process.env で
 * なければ (テスト) 外さずに読むだけ。
 */
function takeDatabaseUrl(env: NodeJS.ProcessEnv): string | null {
  const value = env[DB_URL_ENV];
  if (env === process.env && value !== undefined) {
    delete process.env[DB_URL_ENV];
    if (value.trim() !== "") heldUrl = value;
  }
  if (env !== process.env) return value && value.trim() !== "" ? value : null;
  return heldUrl;
}

/** env から、 DB を開く実装を決める。 */
export function resolveDbTarget(env: NodeJS.ProcessEnv = process.env): DbTarget {
  const configured = String(env[DB_BACKEND_ENV] ?? "").trim().toLowerCase();
  if (configured === "" || configured === "sqlite") {
    // SQLite で動くときも、 URL が置かれていれば子へ渡さないよう外しておく。
    takeDatabaseUrl(env);
    return SQLITE_TARGET;
  }
  if (configured !== "postgres") throw new Error(`${DB_BACKEND_ENV} must be 'sqlite' or 'postgres'.`);
  const url = takeDatabaseUrl(env);
  if (url === null) {
    throw new Error(`${DB_BACKEND_ENV}=postgres needs ${DB_URL_ENV}. Excubitor passes it to the Concordia services from Vault.`);
  }
  return new PostgresTarget(url);
}
