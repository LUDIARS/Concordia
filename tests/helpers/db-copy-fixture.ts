/**
 * 写しの道具のテスト (src/db/copy/*.test.ts、 *.pg.test.ts) で使う、 合成した SQLite の保管庫。
 * 本番のファイルは使わない。 台帳を全部当てた SQLite を一時ディレクトリに作り、 生の接続で行を入れる。
 *
 * SRP: 一時ファイルの保管庫を作ることと、 決まった行を入れることだけ。
 */

import Database from "better-sqlite3";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

import { openMigratedSqlite, type CopyStoreName } from "../../src/db/copy/copy-stores.js";
import { registerCleanup } from "./cleanup.js";

/** 一時ディレクトリ (テストの後に消す)。 */
export function copyTempDir(): string {
  const dir = mkdtempSync(join(tmpdir(), "cc-db-copy-"));
  registerCleanup(() => rmSync(dir, { recursive: true, force: true }));
  return dir;
}

/** 台帳を全部当てた空の保管庫のファイルを作る。 */
export async function createStoreFile(store: CopyStoreName, path: string): Promise<string> {
  await (await openMigratedSqlite(store, path)).close();
  return path;
}

/** 生の接続で触る (行を入れる・壊す)。 閉じてから返す。 */
export function withRaw<T>(path: string, run: (db: Database.Database) => T): T {
  const db = new Database(path);
  try {
    return run(db);
  } finally {
    db.close();
  }
}

/** 本体の DB に、 種類の違う行を入れる (rowid を写す表・AUTOINCREMENT・JSON・設定の鍵・自分を指す外部キー)。 */
export function seedConcordia(path: string): void {
  withRaw(path, (db) => {
    const message = db.prepare(
      "INSERT INTO session_messages (id, session_id, ts, author_type, author_label, content, metadata) VALUES (?, ?, ?, ?, ?, ?, ?)",
    );
    message.run(1, "s-1", 1_000, "human", "a", "first", JSON.stringify({ b: 2, a: [1, { d: 4, c: 3 }] }));
    message.run(2, "s-1", 2_000, "ai", "b", "second", null);
    message.run(5, "s-2", 3_000, "ai", "b", "", "not json {");
    // 消した番号の続き (AUTOINCREMENT は番号を使い回さない)。
    db.prepare("UPDATE sqlite_sequence SET seq = 9 WHERE name = 'session_messages'").run();
    const activity = db.prepare(
      "INSERT INTO auto_loop_activity (rowid, date, project, reference, title, phase, detail) VALUES (?, ?, ?, ?, ?, ?, ?)",
    );
    activity.run(7, "2026-12-01", "Cc", "r-2", "t", "start", "d");
    activity.run(3, "2026-12-01", "Cc", "r-1", "t", "done", "d");
    const history = db.prepare(
      "INSERT INTO major_inject_history (version_id, target_id, parent_version_id, revision, content, actor, change_kind, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
    );
    history.run(1, "x", null, "r1", "c", "a", "create", 1);
    history.run(2, "x", 1, "r2", "c", "a", "update", 2);
    const meta = db.prepare("INSERT INTO schema_meta (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
    meta.run("admin.example", "on");
    meta.run("retention.last_success_at", "123");
    db.prepare("UPDATE autonomous_loop_breaker SET failures = 3, reason = ?").run("seeded");
    db.prepare("INSERT INTO rules_log (ts, rule_id, action, detail) VALUES (?, ?, ?, ?)").run(5, "r", "fire", "x".repeat(3000));
  });
}

/** 観測の保管庫に BLOB の行を入れる。 */
export function seedObservation(path: string): void {
  withRaw(path, (db) => {
    db.prepare("INSERT INTO observation_previews (target, attempt, id, sha, name, bytes) VALUES (?, ?, ?, ?, ?, ?)")
      .run("t", "a", "p1", "s", "n", Buffer.from([0, 1, 2, 255]));
  });
}

/** GLab-UnityHub に時刻の行を入れる (`at` を渡せば、 その形の時刻)。 */
export function seedGlab(path: string, { at = "2026-12-01T00:00:00.000Z" }: { at?: string } = {}): void {
  withRaw(path, (db) => {
    db.prepare(
      "INSERT INTO glab_unity_tokens (id, token_hash, display_prefix, discord_user_id, guild_id, created_at, expires_at) VALUES (?, ?, ?, ?, ?, ?, ?)",
    ).run("tok-1", "h1", "p", "u", "g", at, "2027-01-01T00:00:00.000Z");
  });
}
