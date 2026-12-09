import { describe, expect, it } from "vitest";

import { FROZEN_MIGRATIONS, SCHEMA_FINGERPRINT, schemaFingerprint } from "./migration-ledger.js";
import { migrationChecksum, runMigrations } from "./migrator.js";
import { MIGRATIONS, SCHEMA_VERSION } from "./schema.js";
import Database from "better-sqlite3";

/**
 * 適用済み migration を後から編集すると、 その場では何も起きず、 次に誰かがサービスを
 * 再起動した瞬間に `migration checksum mismatch` で起動不能になる。 2026-08-04 と
 * 2026-08-08 の 2 回、 実際に Concordia がこれで止まった。 ここが落ちる変更は、
 * 本番 DB の台帳を手で直さない限りマージしてはいけない。
 */
const EDIT_APPLIED_MIGRATION = [
  "適用済み migration が編集されている。",
  "新しいテーブル / 列は既存 migration を書き換えず、 末尾に番号付き migration を足すこと。",
  "凍結値の書き換えが正当なのは、 本番 DB の schema_migrations を同時に直すときだけ。",
].join("\n");

describe("migration ledger", () => {
  const frozen = new Map(FROZEN_MIGRATIONS.map((entry) => [entry.version, entry]));

  it.each([160, 162])("adds optional human actions to a database at version %i", (version) => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter(migration => migration.version <= version && migration.version !== 161), version);
      const previousLedger = db.prepare("SELECT * FROM schema_migrations ORDER BY version").all();
      db.exec(`INSERT INTO control_cards(id, source_kind, source_key, card_kind, summary, state, raised_at, created_at, updated_at)
        VALUES ('legacy', 'ask-card', 'q1', 'human_judgment', 'original summary', 'open', 1, 1, 1);
        INSERT INTO discord_pending_questions(session_id, question, options_json, ts)
        VALUES ('legacy', 'original question', '[]', 1);`);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      expect(db.prepare("SELECT summary, state, human_action FROM control_cards WHERE id = 'legacy'").get())
        .toEqual({ summary: "original summary", state: "open", human_action: null });
      expect(db.prepare("SELECT question, human_action FROM discord_pending_questions WHERE session_id = 'legacy'").get())
        .toEqual({ question: "original question", human_action: null });
      expect(db.prepare("SELECT * FROM schema_migrations WHERE version <= ? AND version <> 161 ORDER BY version").all(version))
        .toEqual(previousLedger);
      expect(db.prepare("SELECT version, name FROM schema_migrations WHERE version IN (161, 162) ORDER BY version").all())
        .toEqual([{ version: 161, name: "control-card-human-action" }, { version: 162, name: "desk-actio-routing" }]);
      expect(schemaFingerprint(db)).toBe(SCHEMA_FINGERPRINT);
    } finally {
      db.close();
    }
  });

  it("keeps SCHEMA_VERSION aligned with the newest migration", () => {
    expect(SCHEMA_VERSION).toBe(Math.max(...MIGRATIONS.map((migration) => migration.version)));
  });

  it("freezes every migration that ships", () => {
    const shipped = MIGRATIONS.map((migration) => migration.version).sort((a, b) => a - b);
    const pinned = FROZEN_MIGRATIONS.map((entry) => entry.version).sort((a, b) => a - b);
    // 凍結漏れ (足したのに凍結していない) と、 消滅 (凍結されているのに実装が無い) の
    // 両方をここで捕まえる。 後者は migration をこっそり削った変更。
    expect(pinned).toEqual(shipped);
  });

  it("keeps the declared schema version at the latest shipped migration", () => {
    expect(SCHEMA_VERSION).toBe(Math.max(...MIGRATIONS.map((migration) => migration.version)));
  });

  it("adds plan request identity without changing shipped migrations or historic questions", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter((migration) => migration.version <= 128), 128);
      db.prepare("INSERT INTO discord_pending_questions(session_id,question,options_json,ts) VALUES (?,?,?,?)")
        .run("legacy-session", "historic question", '["yes","no"]', 1);
      const frozenBefore = db.prepare("SELECT version,name,checksum FROM schema_migrations ORDER BY version").all();

      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);

      expect(db.prepare("SELECT version,name,checksum FROM schema_migrations WHERE version <= 128 ORDER BY version").all())
        .toEqual(frozenBefore);
      expect(db.prepare("SELECT question,kind,provider_request_id FROM discord_pending_questions WHERE session_id=?").get("legacy-session"))
        .toEqual({ question: "historic question", kind: "question", provider_request_id: null });
      expect(db.prepare("SELECT name FROM schema_migrations WHERE version=?").get(131))
        .toEqual({ name: "provider-plan-approval-identity" });
      const insert = db.prepare("INSERT INTO discord_pending_questions(session_id,question,options_json,ts,kind,provider_request_id) VALUES (?,?,?,?,?,?)");
      insert.run("plan-a", "approve", "[]", 2, "plan_approval", "request-1");
      expect(() => insert.run("plan-a", "approve", "[]", 3, "plan_approval", "request-1"))
        .toThrow(/UNIQUE constraint failed/);
      expect(() => insert.run("plan-b", "approve", "[]", 3, "plan_approval", "request-1"))
        .not.toThrow();
    } finally {
      db.close();
    }
  });

  it("keeps the checksum of every applied migration", () => {
    for (const migration of MIGRATIONS) {
      const entry = frozen.get(migration.version);
      expect(entry, `version ${migration.version} は凍結台帳に無い`).toBeDefined();
      expect(migration.name, EDIT_APPLIED_MIGRATION).toBe(entry?.name);
      expect(migrationChecksum(migration), `${migration.version}:${migration.name}\n${EDIT_APPLIED_MIGRATION}`)
        .toBe(entry?.checksum);
    }
  });

  it("adds the transcript time index without changing history or earlier migration checksums", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter(migration => migration.version <= 131), 131);
      db.prepare("INSERT INTO transcript_logs(session_id,seq,ts,kind,payload) VALUES (?,?,?,?,?)")
        .run("history", 1, 10, "text", '{"text":"ESCALATION preserved"}');
      const history = db.prepare("SELECT * FROM transcript_logs").all();
      const ledger = db.prepare("SELECT version,name,checksum FROM schema_migrations ORDER BY version").all();
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      expect(db.prepare("SELECT * FROM transcript_logs").all()).toEqual(history);
      expect(db.prepare("SELECT version,name,checksum FROM schema_migrations WHERE version <= 131 ORDER BY version").all())
        .toEqual(ledger);
      expect(db.prepare("SELECT name FROM sqlite_master WHERE type='index' AND name=?").get("idx_transcript_logs_ts_seq"))
        .toEqual({ name: "idx_transcript_logs_ts_seq" });
    } finally {
      db.close();
    }
  });

  it("keeps the schema that the migrations produce", () => {
    // checksum は version / name / source しか見ないので、 source を据え置いたまま
    // up() の SQL だけ書き換えると素通りする。 その場合起動は通るが、 DB の中身が
    // 「いつ作られたか」で変わり、 環境ごとにスキーマが割れる。
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      expect(schemaFingerprint(db), EDIT_APPLIED_MIGRATION).toBe(SCHEMA_FINGERPRINT);
    } finally {
      db.close();
    }
  });

  it("retains previous Conflux hook results when migration 153 adds delivery evidence", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter((migration) => migration.version <= 152), 152);
      expect(schemaFingerprint(db)).toBe("33a17131bcfb30ca52bbb9caaf9fc50169b165942b4a86a70a584ea4dae1b6ff");
      db.prepare(`INSERT INTO conflux_hook_outbox (key, path, payload, attempts, next_attempt, delivered_at)
        VALUES ('old', '/api/hooks/integration', '{}', 2, 121000, 122000)`).run();
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      expect(db.prepare("SELECT delivered_at, last_failure_at, last_failure_reason FROM conflux_hook_outbox WHERE key = 'old'").get())
        .toEqual({ delivered_at: 122000, last_failure_at: 1000, last_failure_reason: "prior_delivery_failure" });
    } finally {
      db.close();
    }
  });

  it("opts old missions out of autonomy and installs a closed breaker without rewriting the old ledger", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter((entry) => entry.version <= 150), 150);
      db.prepare(`INSERT INTO management_missions
        (id,name,project_codes,goal,allowed_kinds,human_gate_kinds,token_hash,created_at,updated_at,
         max_open_requests,daily_request_limit,review_interval_minutes,status)
        VALUES ('historic','CDGD','["Cf"]','goal','["discussion"]','[]','hash',1,1,3,10,60,'active')`).run();
      const ledger = db.prepare("SELECT * FROM schema_migrations ORDER BY version").all();
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      expect(db.prepare("SELECT * FROM schema_migrations WHERE version <= 150 ORDER BY version").all()).toEqual(ledger);
      expect(db.prepare("SELECT allow_ai_only_evidence, autonomous_evaluation FROM management_missions WHERE id='historic'").get())
        .toEqual({ allow_ai_only_evidence: 0, autonomous_evaluation: 0 });
      expect(db.prepare("SELECT opened_at,cooldown_ms,failures FROM autonomous_loop_breaker WHERE id=1").get())
        .toEqual({ opened_at: null, cooldown_ms: null, failures: 0 });
      expect(db.prepare("SELECT COUNT(*) AS count FROM autonomous_loop_breaker_events").get()).toEqual({ count: 0 });
    } finally {
      db.close();
    }
  });

  it("adds personal budget at 129 without changing an applied 128 ledger or usage budget", () => {
    const db = new Database(":memory:");
    try {
      const upTo129 = MIGRATIONS.filter((entry) => entry.version <= 129);
      runMigrations(db, MIGRATIONS.filter((entry) => entry.version <= 128), 128);
      db.prepare("INSERT INTO usage_budgets(scope,target_id,limit_tokens,updated_at) VALUES ('user','prior-user',123,1)").run();
      const before = db.prepare("SELECT version,name,checksum FROM schema_migrations ORDER BY version").all();
      runMigrations(db, upTo129, 129);
      expect(db.prepare("SELECT version,name,checksum FROM schema_migrations WHERE version <= 128 ORDER BY version").all()).toEqual(before);
      expect(db.prepare("SELECT limit_tokens FROM usage_budgets WHERE target_id='prior-user'").get()).toEqual({ limit_tokens: 123 });
      expect(db.prepare("SELECT name FROM schema_migrations WHERE version=129").get()).toEqual({ name: "personal-ai-budget" });
      for (const name of ["personal_budget_people", "personal_budget_monthly_usage", "personal_budget_session_seen", "personal_budget_ledger"]) {
        expect(db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name=?").get(name)).toEqual({ name });
      }
      const columns = db.prepare("PRAGMA table_info(subsidiaries)").all() as Array<{ name: string; dflt_value: string | null }>;
      expect(columns.find((column) => column.name === "personal_monthly_token_budget")?.dflt_value).toBe("0");
      runMigrations(db, upTo129, 129);
      expect(db.prepare("SELECT COUNT(*) AS count FROM schema_migrations WHERE version=129").get()).toEqual({ count: 1 });
    } finally {
      db.close();
    }
  });

  it("retires the legacy budgets at 180 without touching earlier ledgers (org-key-budget.md B10)", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter((entry) => entry.version <= 176), 176);
      const before = db.prepare("SELECT version,name,checksum FROM schema_migrations ORDER BY version").all();
      db.exec(`
        INSERT INTO usage_budgets(scope,target_id,limit_tokens,updated_at) VALUES ('user','prior-user',123,1);
        INSERT INTO subsidiaries(id,name,daily_token_budget,personal_monthly_token_budget,max_sessions,created_at,updated_at)
          VALUES ('sub_a','glab',10,20,3,1,1);
        INSERT INTO sessions(id,provider,repo_path,host,started_at,last_seen_at,status,metadata) VALUES
          ('s1','claude','/w','h',1,1,'ended','{"budget_suspension":{"at":1},"personal_budget_requester":{"subsidiaryId":"sub_a","discordUserId":"111"},"subsidiary_id":"sub_a"}'),
          ('s2','claude','/w','h',1,1,'ended','{"subsidiary_id":"sub_a"}'),
          ('s3','claude','/w','h',1,1,'ended',NULL);
        INSERT INTO schema_meta(key,value) VALUES ('personal_budget.reward.bounty.s1','5'),('admin.daily_token_budget','100');
      `);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      expect(db.prepare("SELECT version,name,checksum FROM schema_migrations WHERE version <= 176 ORDER BY version").all()).toEqual(before);
      expect(db.prepare("SELECT name FROM schema_migrations WHERE version=180").get()).toEqual({ name: "retire-legacy-budgets" });
      for (const name of ["usage_budgets", "usage_budget_notices", "usage_budget_role_multipliers", "personal_budget_people",
        "personal_budget_monthly_usage", "personal_budget_session_seen", "personal_budget_ledger"]) {
        expect(db.prepare("SELECT name FROM sqlite_master WHERE name=?").get(name)).toBeUndefined();
      }
      const columns = (db.prepare("PRAGMA table_info(subsidiaries)").all() as Array<{ name: string }>).map((column) => column.name);
      expect(columns).not.toContain("daily_token_budget");
      expect(columns).not.toContain("personal_monthly_token_budget");
      expect(columns).not.toContain("max_sessions");
      expect(db.prepare("SELECT name FROM subsidiaries WHERE id='sub_a'").get()).toEqual({ name: "glab" });
      const metadata = (id: string) => (db.prepare("SELECT metadata FROM sessions WHERE id=?").get(id) as { metadata: string | null }).metadata;
      expect(JSON.parse(metadata("s1")!)).toEqual({ subsidiary_id: "sub_a" });
      expect(JSON.parse(metadata("s2")!)).toEqual({ subsidiary_id: "sub_a" });
      expect(metadata("s3")).toBeNull();
      expect(db.prepare("SELECT key FROM schema_meta WHERE key IN ('personal_budget.reward.bounty.s1','admin.daily_token_budget') ORDER BY key").all())
        .toEqual([{ key: "admin.daily_token_budget" }]);
    } finally {
      db.close();
    }
  });

  it("writes exactly the frozen checksums into a fresh ledger", () => {
    // 凍結値が「実装から再計算した値」ではなく「DB に実際に載る値」であることを、
    // migrator を通して確かめる。 ここが一致していれば、 本番 DB の schema_migrations と
    // 同じものを凍結している。
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      const rows = db.prepare("SELECT version, name, checksum FROM schema_migrations ORDER BY version")
        .all() as Array<{ version: number; name: string; checksum: string }>;
      expect(rows).toEqual(FROZEN_MIGRATIONS.map((entry) => ({
        version: entry.version,
        name: entry.name,
        checksum: entry.checksum,
      })));
    } finally {
      db.close();
    }
  });

  it("refuses a migration whose checksum changed after it was applied", () => {
    // ゲートが本当に噛むことの確認。適用済み DB に編集を模した migration を渡すと落ちる。
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      const edited = MIGRATIONS.map((migration) => migration.version === 41
        ? { ...migration, source: `${migration.source} /* edited */` }
        : migration);
      expect(() => runMigrations(db, edited, SCHEMA_VERSION))
        .toThrow("migration checksum mismatch at 41:baseline-v41");
    } finally {
      db.close();
    }
  });
});
