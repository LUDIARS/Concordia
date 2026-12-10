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
import { kvConfigTable, type KvConfigTableName } from "../../src/db/kv-config-table.js";
import { PortSettingsStore } from "../../src/admin/settings-store.js";
import { makeDiscordConfigRepo, type DiscordConfigRepo } from "../../src/db/discord-repo.js";
import { makeSlackConfigRepo, type SlackConfigRepo } from "../../src/db/slack-config-repo.js";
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

/** migration を適用しない生の in-memory DB と、 その上の口 (表を自分で作る部品のテスト用)。 */
export function makeRawTestDbPort(): { db: Database.Database; port: DbPort } {
  const db = makeRawTestDb();
  return { db, port: testDbPort(db) };
}

/** テスト終了後に自動削除されるテンポラリディレクトリ。 */
export function makeTestDir(prefix = "concordia-test-"): string {
  const dir = mkdtempSync(join(tmpdir(), prefix));
  registerCleanup(() => rmSync(dir, { recursive: true, force: true }));
  return dir;
}

const CONFIG_TABLES: KvConfigTableName[] = ["schema_meta", "discord_config", "slack_config"];

/**
 * 設定の表 (schema_meta / discord_config / slack_config) の写しを DB から読み直す。 写しは口ごとに 1 つで、
 * 同期の読み取りは写しから返る。 db (同じ接続) へ直に書いた後は、 これを待ってから repo で読む。
 */
export async function refreshTestConfig(db: Database.Database): Promise<void> {
  const port = testDbPort(db);
  await Promise.all(CONFIG_TABLES.map((table) => kvConfigTable(port, table).refresh()));
}

/** 写しを読み終えた schema_meta の設定 (AdminState などへ渡す)。 */
export async function testSettingsStore(db: Database.Database): Promise<PortSettingsStore> {
  await refreshTestConfig(db);
  return new PortSettingsStore(testDbPort(db));
}

/** 写しを読み終えた discord_config の repo。 */
export async function testDiscordConfig(db: Database.Database, scope = ""): Promise<DiscordConfigRepo> {
  await refreshTestConfig(db);
  return makeDiscordConfigRepo(testDbPort(db), scope);
}

/** 写しを読み終えた slack_config の repo。 */
export async function testSlackConfig(db: Database.Database): Promise<SlackConfigRepo> {
  await refreshTestConfig(db);
  return makeSlackConfigRepo(testDbPort(db));
}
