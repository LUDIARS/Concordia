/**
 * Postgres の口を開く入口 (spec/design/db-port.md §15.2)。 `openDbPort` (src/db/index.ts) と別の保管庫
 * (src/db/side-store/side-db.ts) が env で Postgres を選んだときに、 動的な import で読み込む。
 *
 * 本体の DB は、 開くたびに Postgres の台帳の migration を当ててスキーマの指紋を確かめる (postgres-migrator.ts)。
 * 失敗したら借りた接続の束を返して投げる (半端に開いた口を残さない)。
 *
 * SRP: 接続の束を借りて口を作り、 migration を当てる順番だけ。
 */

import type { PostgresTarget } from "../db-target.js";
import type { PortMigration } from "../port-migrator.js";
import type { CreateDbPortOptions } from "../port/db-port.js";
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
  readonly port?: CreateDbPortOptions;
}

/** Postgres の口を開く。 */
export async function openPostgresPort(target: PostgresTarget, options: OpenPostgresOptions = {}): Promise<DbPort> {
  const lease = await acquirePostgresPool({
    url: target.connectionUrl(),
    ...(options.schema ? { schema: options.schema } : {}),
    ...(options.readOnly ? { readOnly: true } : {}),
  });
  const port = createPostgresDbPort(lease, options.port);
  try {
    if (options.migrations) {
      await migratePostgres(port, options.migrations, { expectedFingerprint: options.expectedFingerprint ?? null });
    }
    return port;
  } catch (error) {
    await port.close().catch(() => undefined);
    throw error;
  }
}
