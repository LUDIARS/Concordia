/**
 * Concordia の DB をどの実装で開くか (spec/design/db-port.md §15.2・§17.2)。
 *
 * - 既定は SQLite (`CONCORDIA_DB_PATH`)。 Postgres への切り替え (移行の C-12) までは本番もこれ。
 * - `CONCORDIA_DB_BACKEND=postgres` で Postgres を使う。 接続 URL は `CONCORDIA_DATABASE_URL` (書き込みのロール)。
 *   読むだけのプロセスには `CONCORDIA_DATABASE_READONLY_URL` (読み取り専用のロール) だけを渡す (配り先の表は
 *   credential-distribution.ts)。 Excubitor が Vault からサービスごとに渡す。 どちらも無ければ SQLite へ戻さずに止める。
 * - 読み取り専用の口 (`readOnly`) は、 読み取り専用の URL があればそれで開く。 書き込みの URL しか無いプロセスは、
 *   その URL で読み取り専用のトランザクションにする (前と同じ)。 読み取り専用の URL しか無いプロセスが書ける口を
 *   開こうとしたら止める。
 *
 * 接続 URL はパスワードを含む。 最初に読んだときに process.env から外して預かる (process-credentials.ts。 Concordia が
 * 起動する子のプロセスは process.env を受け継ぐので、 そこへ渡さない)。 目標 (target) の外へも出さない: 列挙できる項目にも、
 * JSON にも、 inspect の表示にも出ない。
 *
 * Postgres を選んでも `CONCORDIA_DB_PATH` は置き場の基準として使い続ける (別の保管庫・意思決定の記録の
 * SQLite・ログの書庫の置き場は、 そのパスのディレクトリから決める)。
 *
 * SRP: 実装の選び方だけ。 URL を預かるのは process-credentials.ts。
 */
import { DB_READONLY_URL_ENV, DB_URL_ENV, processCredential } from "./process-credentials.js";

export { DB_READONLY_URL_ENV, DB_URL_ENV } from "./process-credentials.js";

export const DB_BACKEND_ENV = "CONCORDIA_DB_BACKEND";

export interface SqliteTarget {
  readonly kind: "sqlite";
}

export const SQLITE_TARGET: SqliteTarget = Object.freeze({ kind: "sqlite" });

export class PostgresTarget {
  readonly #url: string | null;
  readonly #readOnlyUrl: string | null;

  /** @param url 書き込みのロールの URL (読むだけのプロセスは null)。 @param readOnlyUrl 読み取り専用のロールの URL。 */
  constructor(url: string | null, readOnlyUrl: string | null = null) {
    const usable = (value: string | null): boolean => typeof value === "string" && value.trim() !== "";
    if (!usable(url) && !usable(readOnlyUrl)) throw new Error("A Postgres target needs a connection URL.");
    this.#url = usable(url) ? url : null;
    this.#readOnlyUrl = usable(readOnlyUrl) ? readOnlyUrl : null;
    Object.freeze(this);
  }

  get kind(): "postgres" {
    return "postgres";
  }

  /** 書ける口を開けるか (書き込みのロールの URL を持つか)。 */
  get writable(): boolean {
    return this.#url !== null;
  }

  /**
   * 接続 URL。 driver へ渡すときだけ読む。 `readOnly` なら読み取り専用のロールの URL を先に使う。
   * 書ける口なのに書き込みの URL が無ければ止める。
   */
  connectionUrl(options: { readOnly?: boolean } = {}): string {
    if (options.readOnly && this.#readOnlyUrl !== null) return this.#readOnlyUrl;
    if (this.#url !== null) return this.#url;
    throw new Error(`This process has only the read-only Postgres credential (${DB_READONLY_URL_ENV}); it cannot open the database for writing.`);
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

/** env から、 DB を開く実装を決める。 */
export function resolveDbTarget(env: NodeJS.ProcessEnv = process.env): DbTarget {
  const configured = String(env[DB_BACKEND_ENV] ?? "").trim().toLowerCase();
  // SQLite で動くときも、 URL が置かれていれば子へ渡さないよう外しておく (processCredential が預かる)。
  const url = processCredential(DB_URL_ENV, env);
  const readOnlyUrl = processCredential(DB_READONLY_URL_ENV, env);
  if (configured === "" || configured === "sqlite") return SQLITE_TARGET;
  if (configured !== "postgres") throw new Error(`${DB_BACKEND_ENV} must be 'sqlite' or 'postgres'.`);
  if (url === null && readOnlyUrl === null) {
    throw new Error(`${DB_BACKEND_ENV}=postgres needs ${DB_URL_ENV} (or ${DB_READONLY_URL_ENV} for a read-only process). Excubitor passes it to the Concordia services from Vault.`);
  }
  return new PostgresTarget(url, readOnlyUrl);
}
