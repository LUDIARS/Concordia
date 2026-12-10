#!/usr/bin/env node
/**
 * Concordia の DB (本体と 4 つの別の保管庫) を SQLite と Postgres の間で写す運用者の道具 (spec/feature/db-copy.md)。
 * Concordia のサービスもコードもこれを自動では走らせない。 使い方は引数なしで表示する。
 *
 *   node --import tsx tools/db-copy.mjs stores
 *   node --import tsx tools/db-copy.mjs scan --store concordia --db <concordia.db>
 *
 * 接続 URL は env CONCORDIA_COPY_DATABASE_URL から読む (コマンドラインに置かない)。
 */
import { DbCopyToolError, formatDbCopyResult, runDbCopyTool } from "../src/db/copy/copy-tool.ts";

try {
  const { options, result, ok } = await runDbCopyTool(process.argv.slice(2));
  process.stdout.write(`${options.json ? JSON.stringify(result, null, 2) : formatDbCopyResult(result)}\n`);
  if (!ok) process.exitCode = 1;
} catch (error) {
  process.stderr.write(`${error instanceof DbCopyToolError ? error.message : `db-copy failed: ${error?.message ?? error}`}\n`);
  process.exitCode = 1;
}
