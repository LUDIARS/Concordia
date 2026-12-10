#!/usr/bin/env node
/**
 * Postgres の baseline (src/db/postgres/baselines/*.ts) を、 今の SQLite の台帳から作り直す (spec/design/db-port.md §15.7)。
 *
 *   node --import tsx tools/generate-postgres-baselines.mjs          # 書き直す
 *   node --import tsx tools/generate-postgres-baselines.mjs --check  # 食い違いがあれば 1 で終わる
 *
 * 一度 Postgres の台帳に当てた baseline は書き直さない (書き直すと台帳の checksum が合わなくなる)。 SQLite の台帳に版を
 * 足したら、 Postgres の台帳にも同じ変更の版を足す。 この道具は、 まだどこにも当てていない baseline を作るときに使う。
 */
import { readFile, writeFile } from "node:fs/promises";
import { fileURLToPath } from "node:url";

import { BASELINE_TARGETS, buildBaseline } from "../src/db/postgres/baseline-targets.ts";
import { baselineModuleSource, baselineModulePath } from "../src/db/postgres/baseline-module.ts";

const root = fileURLToPath(new URL("..", import.meta.url));
const check = process.argv.includes("--check");
let stale = 0;
for (const target of BASELINE_TARGETS) {
  const path = `${root}${baselineModulePath(target)}`;
  const source = baselineModuleSource(target, await buildBaseline(target));
  const current = await readFile(path, "utf8").catch(() => null);
  if (current === source) continue;
  if (check) {
    stale += 1;
    process.stderr.write(`stale: ${baselineModulePath(target)}\n`);
  } else {
    await writeFile(path, source);
    process.stdout.write(`wrote ${baselineModulePath(target)}\n`);
  }
}
process.exitCode = stale > 0 ? 1 : 0;
