/**
 * Postgres の口を開く入口 (spec/design/db-port.md §15.2・§15.7)。 `openDbPort` (src/db/index.ts) と別の保管庫
 * (src/db/side-store/side-db.ts) が env で Postgres を選んだときに、 動的な import で読み込む。
 *
 * 本体の DB は、 開くたびに Postgres の台帳の migration を当ててスキーマの指紋を確かめる (postgres-migrator.ts)。
 * 別の保管庫はスキーマ (`schema`) ごとに置き、 書ける口で開くときはスキーマが無ければ作ってから当てる。
 * 失敗したら借りた接続の束を返して投げる (半端に開いた口を残さない)。
 *
 * SRP: 接続の束を借りて口を作り、 migration を当てる順番だけ。
 */

import type { PostgresTarget } from "../db-target.js";
import type { PortMigration } from "../port-migrator.js";
import { queryOne, type CreateDbPortOptions } from "../port/db-port.js";
import type { DbPort } from "../port/types.js";
import { acquirePostgresPool } from "./postgres-connection.js";
import { createPostgresDbPort } from "./postgres-driver.js";
import { migratePostgres } from "./postgres-migrator.js";

export interface OpenPostgresOptions {
  /** search_path に置くスキーマ (別の保管庫)。 無ければ DB の既定のスキーマ。 */
  readonly schema?: string;
  readonly readOnly?: boolean;
  /** 当てる migration。 無ければ当てない (本体が当てた DB を開く道具・worker)。 */
  readonly migrations?: readonly PortMigration[];
  readonly expectedFingerprint?: string | null;
  /** スキーマがまだ無ければ作らずに null を返す (使っていない保管庫を作らない)。 */
  readonly onlyIfSchemaExists?: boolean;
  readonly port?: CreateDbPortOptions;
}

/** Postgres の識別子として埋め込んでよいスキーマ名 (postgres-connection.ts と同じ形)。 */
const SCHEMA_NAME = /^[a-z_][a-z0-9_]{0,62}$/;

/** Postgres の口を開く。 */
export async function openPostgresPort(target: PostgresTarget, options: OpenPostgresOptions & { onlyIfSchemaExists: true }): Promise<DbPort | null>;
export async function openPostgresPort(target: PostgresTarget, options?: OpenPostgresOptions): Promise<DbPort>;
export async function openPostgresPort(target: PostgresTarget, options: OpenPostgresOptions = {}): Promise<DbPort | null> {
  if (options.schema !== undefined && !SCHEMA_NAME.test(options.schema)) throw new TypeError("invalid Postgres schema name");
  const lease = await acquirePostgresPool({
    url: target.connectionUrl({ readOnly: options.readOnly === true }),
    ...(options.schema ? { schema: options.schema } : {}),
    ...(options.readOnly ? { readOnly: true } : {}),
  });
  const port = createPostgresDbPort(lease, options.port);
  try {
    if (options.schema) {
      const exists = await queryOne(port, "SELECT 1 AS present FROM pg_namespace WHERE nspname = ?", [options.schema]);
      if (!exists) {
        if (options.onlyIfSchemaExists) {
          await port.close();
          return null;
        }
        // 読み取り専用の口はスキーマを作れない (SQLite の fileMustExist と同じく止める)。
        if (options.readOnly) throw new Error(`The Postgres schema ${options.schema} does not exist.`);
        await port.transaction((tx) => tx.exec(`CREATE SCHEMA IF NOT EXISTS "${options.schema}"`), { mode: "write" });
      }
    }
    if (options.migrations && !options.readOnly) {
      await migratePostgres(port, options.migrations, { expectedFingerprint: options.expectedFingerprint ?? null });
    }
    return port;
  } catch (error) {
    await port.close().catch(() => undefined);
    throw error;
  }
}
