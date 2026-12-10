/**
 * Postgres で回すテスト (*.pg.test.ts) の準備 (spec/design/db-port.md §15.8)。
 *
 * 使い捨ての DB は @ludiars/test-db が作って消す。 TEST_DATABASE_URL が無ければ before のフックで落ちる
 * (飛ばさない)。 本体の DB の baseline を当てた雛形 (template) を 1 回だけ作り、 ファイルごとにそこから複製する。
 *
 * SRP: テスト用の Postgres の口を開くことだけ。
 */

import { createHash } from "node:crypto";
import { useTestDatabase } from "@ludiars/test-db/vitest";
import { PostgresTarget } from "../../src/db/db-target.js";
import { CONCORDIA_POSTGRES_MIGRATIONS } from "../../src/db/postgres/concordia-migrations.js";
import { CONCORDIA_POSTGRES_BASELINE } from "../../src/db/postgres/baselines/concordia.js";
import { openPostgresPort } from "../../src/db/postgres/open-postgres.js";
import { acquirePostgresPool } from "../../src/db/postgres/postgres-connection.js";
import { createPostgresDbPort } from "../../src/db/postgres/postgres-driver.js";
import type { DbPort } from "../../src/db/port/types.js";

/** baseline の文が変われば雛形も作り直す (鍵は文の hash)。 */
function concordiaTemplateKey(): string {
  const digest = createHash("sha256").update(CONCORDIA_POSTGRES_BASELINE.join("\n;\n")).digest("hex");
  return `concordia_${digest.slice(0, 24)}`;
}

/** 本体の DB の migration を当てる (雛形を作るときに 1 回)。 */
export async function migrateConcordia(url: string): Promise<void> {
  const port = await openPostgresPort(new PostgresTarget(url), { migrations: CONCORDIA_POSTGRES_MIGRATIONS });
  await port.close();
}

/** このファイル用の、 本体の DB の baseline を当てた使い捨ての DB。 */
export function useConcordiaPostgres(): { readonly url: string; readonly name: string } {
  return useTestDatabase({ template: { key: concordiaTemplateKey(), migrate: migrateConcordia } });
}

/** このファイル用の、 空の使い捨ての DB。 */
export function useEmptyPostgres(): { readonly url: string; readonly name: string } {
  return useTestDatabase();
}

/**
 * migration を当てずに口を開く。 `serializeWrites: false` は書き込み全体のロックを外す (行のロック・助言ロック
 * そのものの振る舞いを確かめるとき)。 schema を渡すと search_path に置く。
 */
export async function openTestPort(url: string, options: { serializeWrites?: boolean; schema?: string } = {}): Promise<DbPort> {
  const lease = await acquirePostgresPool({ url, ...(options.schema ? { schema: options.schema } : {}) });
  return createPostgresDbPort(lease, { serializeWrites: options.serializeWrites ?? true });
}
