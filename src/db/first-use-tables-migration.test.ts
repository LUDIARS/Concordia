import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";

import { registerCleanup } from "../../tests/helpers/cleanup.js";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { ChoresRepository } from "../chores/repository.js";
import { DailyGoalAlertRepository } from "../daily-goal-run/alert-repository.js";
import { DailyGoalDayRepository } from "../daily-goal-run/day-repository.js";
import { DailyGoalDraftRepository } from "../daily-goal-run/draft-repository.js";
import { DailyGoalRepository } from "../daily-goal-run/repository.js";
import { ToolTestJobs } from "../developer-tools/test-jobs.js";
import { initializeLedger } from "../knowledge-flow/article-ledger.js";
import { watchedChannels } from "../knowledge-flow/watched-channels.js";
import { knowledgeSearchRequestStore } from "../knowledge-search/request-store.js";
import { knowledgeSearchTagStore } from "../knowledge-search/tag-store.js";
import { MeetingLinkStore } from "../meeting-links/store.js";
import { SprintDialoguesRepository } from "../sprint-dialogues/repository.js";
import { TriageRepository } from "../taskflow/triage-repository.js";
import { runMigrations } from "./migrator.js";
import { createSqliteDbPort } from "./port/sqlite-driver.js";
import type { DbPort } from "./port/types.js";
import { applyMigrations, MIGRATIONS } from "./schema.js";

function freshDb(): Database.Database {
  const db = new Database(":memory:");
  registerCleanup(() => db.close());
  return db;
}

type SchemaObject = { type: string; name: string; sql: string | null };

function schemaObjects(db: Database.Database): SchemaObject[] {
  return db.prepare("SELECT type, name, sql FROM sqlite_master WHERE name NOT LIKE 'sqlite_%' ORDER BY type, name").all() as SchemaObject[];
}

/** 前に初回の利用で表を作っていた入口を、 1 つずつ呼ぶ (表を作るところまで)。 */
async function runFirstUseSchemas(port: DbPort): Promise<void> {
  const call = (owner: object, member: string): Promise<void> => (owner as Record<string, () => Promise<void>>)[member]!.call(owner);
  await call(new AutoLoopRepository(port), "schema");
  await ChoresRepository.open(port);
  await call(new DailyGoalAlertRepository(port), "schema");
  await call(new DailyGoalDayRepository(port), "schema");
  await call(new DailyGoalDraftRepository(port), "schema");
  await call(new DailyGoalRepository(port), "schema");
  await ToolTestJobs.open(port);
  await initializeLedger(port);
  await watchedChannels(port).list();
  await knowledgeSearchRequestStore(port).trialContext(0);
  await knowledgeSearchTagStore(port).get("unknown-document");
  await call(new MeetingLinkStore(port), "ensure");
  await call(new SprintDialoguesRepository(port), "schema");
  await call(new TriageRepository(port), "schema");
}

describe("first-use tables migration (181)", () => {
  it("already holds every table, column and index the repos used to create on first use", async () => {
    const db = freshDb();
    applyMigrations(db);
    const before = schemaObjects(db);
    await runFirstUseSchemas(createSqliteDbPort(db));
    // 初回の利用の DDL が何かを作ったら、 その表・列・索引は migration に無い (新しい版で台帳に載せること)。
    expect(schemaObjects(db)).toEqual(before);
  });

  it("keeps tables made on first use before the migration and adds the columns they lacked", () => {
    const db = freshDb();
    runMigrations(db, MIGRATIONS.filter((migration) => migration.version <= 180), 180);
    db.exec(`CREATE TABLE daily_goal_checkpoints (
      id TEXT PRIMARY KEY, goal_id TEXT NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, evidence TEXT NOT NULL,
      progress INTEGER NOT NULL DEFAULT 0, report TEXT, decision TEXT NOT NULL DEFAULT 'pending'
    )`);
    db.prepare("INSERT INTO daily_goal_checkpoints (id, goal_id, at, kind, evidence) VALUES ('c1', 'g1', 1, 'check', 'e')").run();
    applyMigrations(db);
    const columns = (db.prepare("PRAGMA table_info(daily_goal_checkpoints)").all() as Array<{ name: string }>).map((column) => column.name);
    expect(columns).toContain("judgment");
    expect(db.prepare("SELECT id, judgment FROM daily_goal_checkpoints").all()).toEqual([{ id: "c1", judgment: null }]);
    expect(db.prepare("SELECT name FROM sqlite_master WHERE name = 'daily_goal_checkpoints_goal'").get()).toEqual({ name: "daily_goal_checkpoints_goal" });
  });
});
