/**
 * テスト用 in-memory SQLite ファクトリ.
 *
 * `new Database(":memory:") + applyMigrations(db)` の逐語コピーを置き換える。
 * 生成した DB は cleanup レジストリに登録され、テスト終了後に必ず close される
 * (better-sqlite3 のネイティブハンドルは GC 任せにするとスイート全体で蓄積する)。
 */

import Database from "better-sqlite3";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { applyMigrations } from "../../src/db/schema.js";
import { createSqliteDbPort } from "../../src/db/port/sqlite-driver.js";
import type { DbPort } from "../../src/db/port/types.js";
import { registerCleanup } from "./cleanup.js";

export function makeTestDb(): Database.Database {
  const db = new Database(":memory:");
  applyMigrations(db);
  registerCleanup(() => db.close());
  return db;
}

/**
 * migration を当てた in-memory DB と、 その上の非同期の口 (spec/design/db-port.md)。 口へ移した repo の
 * テストは port を、 準備と確かめの SQL は db (同じ接続) を使う。 口のトランザクションの中で db を使うと
 * DbPortMisuseError になる (移行の間の見張り)。
 */
export function makeTestDbPort(): { db: Database.Database; port: DbPort } {
  const db = makeTestDb();
  return { db, port: testDbPort(db) };
}

const portsByDb = new WeakMap<Database.Database, DbPort>();

/** テストの DB の口 (1 つの接続に口は 1 つなので、 2 回目からは同じ口を返す)。 */
export function testDbPort(db: Database.Database): DbPort {
  let port = portsByDb.get(db);
  if (!port) {
    port = createSqliteDbPort(db);
    portsByDb.set(db, port);
  }
  return port;
}

/** migration を適用しない生の in-memory DB (schema.test 等の migration 検証用)。 */
export function makeRawTestDb(): Database.Database {
  const db = new Database(":memory:");
  registerCleanup(() => db.close());
  return db;
}

/** テスト終了後に自動削除されるテンポラリディレクトリ。 */
export function makeTestDir(prefix = "concordia-test-"): string {
  const dir = mkdtempSync(join(tmpdir(), prefix));
  registerCleanup(() => rmSync(dir, { recursive: true, force: true }));
  return dir;
}
