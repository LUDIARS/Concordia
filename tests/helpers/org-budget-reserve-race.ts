/**
 * 組織キー予算の並行のテスト (port-org-budget-store.test.ts) の子プロセス。 同じ DB ファイルを別のプロセスで開いて口を付け、
 * 合図のファイルが現れたら口の上の予約を続けて取り、 通った数と断られた数を stdout に JSON で出す。
 *
 * 引数: <DB のパス> <人の ID> <回数> <合図のファイル>
 */
import Database from "better-sqlite3";
import { existsSync } from "node:fs";
import { createSqliteDbPort } from "../../src/db/port/sqlite-driver.js";
import { applyMigrations } from "../../src/db/schema.js";
import { PortOrgBudgetStore } from "../../src/org-budget/port-org-budget-store.js";

const [dbPath, personId, countArg, goFile] = process.argv.slice(2);
if (!dbPath || !personId || !countArg || !goFile) throw new Error("usage: <db> <personId> <count> <goFile>");

const db = new Database(dbPath);
try {
  applyMigrations(db);
  const store = new PortOrgBudgetStore({ db: createSqliteDbPort(db), keyring: null });
  const deadline = Date.now() + 20_000;
  while (!existsSync(goFile)) {
    if (Date.now() > deadline) throw new Error("go signal never arrived");
  }
  let ok = 0;
  let refused = 0;
  for (let i = 0; i < Number(countArg); i += 1) {
    const result = await store.reserve({
      nowMs: Date.parse("2026-12-09T03:00:00Z"), launchKind: "consult", vendor: "anthropic", model: "claude-opus-5-5",
      subject: { kind: "person", personId, companyId: "sub1" }, sessionId: `s-${process.pid}`,
      estimate: { microUsd: 1, turns: 1 }, requester: null,
    });
    if (result.ok) ok += 1;
    else refused += 1;
  }
  process.stdout.write(JSON.stringify({ ok, refused }));
} finally {
  db.close();
}
