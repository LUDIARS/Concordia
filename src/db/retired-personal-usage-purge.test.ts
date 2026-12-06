import { existsSync, mkdtempSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import Database from "better-sqlite3";
import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { applyMigrations } from "./schema.js";
import { closeDb, openDb } from "./index.js";
import { purgeRetiredPersonalUsage, RETIRED_HQ_SITE_USAGE_KEY } from "./retired-personal-usage-purge.js";

const MARKER = "PERSONAL-PLAN-MARKER-7f3a";

let dir: string;
beforeEach(() => { dir = mkdtempSync(join(tmpdir(), "cc-retired-usage-")); });
afterEach(() => { closeDb(); rmSync(dir, { recursive: true, force: true }); });

function seed(path: string): void {
  const db = new Database(path);
  applyMigrations(db);
  db.prepare(`INSERT OR REPLACE INTO schema_meta(key, value) VALUES (?, ?)`)
    .run(RETIRED_HQ_SITE_USAGE_KEY, JSON.stringify({ "site-a": { plan: MARKER, used_weekly_pct: 42 } }));
  db.prepare(`INSERT OR REPLACE INTO schema_meta(key, value) VALUES (?, ?)`).run("federation.hq.remote_threads", "{}");
  const insert = db.prepare(`INSERT INTO cost_limit_samples
    (ts, provider, plan, used_5h_pct, used_weekly_pct, reset_5h_at, reset_weekly_at) VALUES (?, ?, ?, ?, ?, ?, ?)`);
  insert.run(100, "claude-code", MARKER, 10, 42, 200, 300);
  insert.run(100, "codex-cli", "pro", null, 5, null, 300);
  db.close();
}

function containsMarker(path: string): boolean {
  return [path, `${path}-wal`].some((file) => existsSync(file) && readFileSync(file).includes(MARKER));
}

describe("purgeRetiredPersonalUsage", () => {
  it("removes stored site usage and Claude limit samples, keeping other rows", () => {
    const path = join(dir, "cc.db");
    seed(path);
    const db = new Database(path);
    try {
      expect(purgeRetiredPersonalUsage(db)).toEqual({ siteUsageRows: 1, limitSampleRows: 1, walCheckpointed: true });
      expect(db.prepare(`SELECT value FROM schema_meta WHERE key = ?`).get(RETIRED_HQ_SITE_USAGE_KEY)).toBeUndefined();
      expect(db.prepare(`SELECT value FROM schema_meta WHERE key = ?`).get("federation.hq.remote_threads")).toEqual({ value: "{}" });
      expect(db.prepare(`SELECT provider FROM cost_limit_samples`).all()).toEqual([{ provider: "codex-cli" }]);
      // secure_delete で消した領域は 0 で上書きされ、 WAL も切り詰められる。
      expect(Number(db.pragma("secure_delete", { simple: true }))).toBe(0);
    } finally {
      db.close();
    }
    expect(containsMarker(path)).toBe(false);
  });

  it("does nothing when nothing is left (idempotent)", () => {
    const path = join(dir, "cc.db");
    seed(path);
    const db = new Database(path);
    try {
      purgeRetiredPersonalUsage(db);
      expect(purgeRetiredPersonalUsage(db)).toEqual({ siteUsageRows: 0, limitSampleRows: 0, walCheckpointed: null });
    } finally {
      db.close();
    }
  });

  it("runs when the Concordia DB is opened", () => {
    const path = join(dir, "cc.db");
    seed(path);
    const db = openDb(path);
    expect(db.prepare(`SELECT COUNT(*) AS n FROM cost_limit_samples WHERE provider = 'claude-code'`).get()).toEqual({ n: 0 });
    expect(db.prepare(`SELECT COUNT(*) AS n FROM schema_meta WHERE key = ?`).get(RETIRED_HQ_SITE_USAGE_KEY)).toEqual({ n: 0 });
  });
});
