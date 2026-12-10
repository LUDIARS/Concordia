/**
 * Postgres の baseline を作る元 (SQLite の台帳) と、 作り方の設定の一覧 (spec/design/db-port.md §15.7)。
 *
 * 本体の DB と 4 つの別の保管庫 (side-stores.ts) ごとに、 SQLite の migration を全部当てた in-memory の DB を開いて
 * baseline-generator.ts で Postgres の文にする。 作った文は `baselines/*.ts` に凍結し、 道具
 * (`tools/generate-postgres-baselines.mts`) が書き直し、 テスト (baselines.test.ts) が食い違いを見つける。
 *
 * 実行時には読まない (道具とテストだけ。 写しの道具 src/db/copy/ も同じ設定で表と列の型を読む)。
 *
 * SRP: 元の台帳と作り方の設定だけ。
 */

import Database from "better-sqlite3";

import { OBSERVATION_MIGRATIONS } from "../../cloud-observation/observation-db.js";
import { AWS_JOURNAL_MIGRATIONS } from "../../cloud-work/aws-journal-db.js";
import { COLAB_JOURNAL_MIGRATIONS } from "../../cloud-work/colab-journal-db.js";
import { GLAB_UNITY_HUB_MIGRATIONS } from "../../glab-unity-hub/adapters/hub-db.js";
import { delegationCallNameExpr, delegationRunIdExpr } from "../delegation-session-links-query.js";
import { legacySqliteDatabase } from "../port/sqlite-driver.js";
import { applyMigrations } from "../schema.js";
import { openSideDb } from "../side-store/side-db.js";
import type { SideStoreName } from "../side-store/side-stores.js";
import { postgresBaselineStatements, type BaselineOptions } from "./baseline-generator.js";

export type BaselineTargetName = "concordia" | SideStoreName;

/**
 * 本体の DB で `rowid` を使う表 (並べる・選ぶ・返す)。 SQL に `rowid` を書く表を足したら、 ここにも足す。
 */
export const CONCORDIA_ROWID_TABLES: readonly string[] = Object.freeze([
  "auto_loop_activity",
  "conflux_hook_outbox",
  "daily_goal_alerts",
  "daily_goal_cards",
  "daily_goal_checkpoints",
  "delegation_runs",
  "discord_session_channels",
  "harness_session_audit",
  "knowledge_flow_notifications",
  "knowledge_flow_receipts",
  "org_budget_notices",
  "org_budget_usage",
  "powershell_command_audit",
  "rules_log",
  "session_messages",
  "session_stats",
  "sprint_dialogue_conversations",
  "sprint_dialogue_events",
  "sprint_dialogue_notices",
  "sprint_dialogues",
  "transcript_logs",
]);

const CONCORDIA_OPTIONS: BaselineOptions = {
  rowidTables: CONCORDIA_ROWID_TABLES,
  expressionIndexes: {
    // migration 155 の索引。 SQLite と同じ意味の式を、 実行時の照会と同じ関数から作る。
    idx_sessions_delegation_run: `CREATE INDEX "idx_sessions_delegation_run" ON "sessions" ((${delegationRunIdExpr("postgres")}))`,
    idx_sessions_delegation_call: `CREATE INDEX "idx_sessions_delegation_call" ON "sessions" ((${delegationCallNameExpr("postgres")}), "started_at")`,
  },
};

/** GLab-UnityHub の時刻の列 (ISO 8601 の文字 → timestamptz。 §12.2)。 */
const GLAB_TIME_COLUMNS: readonly string[] = [
  "glab_unity_tokens.created_at", "glab_unity_tokens.expires_at", "glab_unity_tokens.last_used_at", "glab_unity_tokens.revoked_at",
  "glab_unity_audit.at",
  "glab_unity_calliope.generated_at",
  "glab_unity_spec_jobs.enqueued_at", "glab_unity_spec_jobs.claimed_at", "glab_unity_spec_jobs.done_at",
  "glab_unity_spec_drafts.created_at", "glab_unity_spec_drafts.updated_at",
];

/** 別の保管庫の SQLite の台帳。 */
export const SIDE_STORE_SQLITE_MIGRATIONS = {
  cloud_observation: OBSERVATION_MIGRATIONS,
  cloud_aws: AWS_JOURNAL_MIGRATIONS,
  cloud_colab: COLAB_JOURNAL_MIGRATIONS,
  glab_unity_hub: GLAB_UNITY_HUB_MIGRATIONS,
} as const;

const SIDE_OPTIONS: Record<SideStoreName, BaselineOptions> = {
  cloud_observation: {},
  cloud_aws: {},
  cloud_colab: {},
  glab_unity_hub: { columnTypes: Object.fromEntries(GLAB_TIME_COLUMNS.map((column) => [column, "timestamptz"])) },
};

/** baseline の作り方の設定 (rowid の列を足す表・列の型の上書き・式の索引)。 */
export function baselineOptionsFor(target: BaselineTargetName): BaselineOptions {
  return target === "concordia" ? CONCORDIA_OPTIONS : SIDE_OPTIONS[target];
}

export const BASELINE_TARGETS: readonly BaselineTargetName[] = Object.freeze(["concordia", "cloud_observation", "cloud_aws", "cloud_colab", "glab_unity_hub"]);

/** 1 つの元の台帳から、 今の SQLite のスキーマの Postgres の baseline の文を作る。 */
export async function buildBaseline(target: BaselineTargetName): Promise<string[]> {
  if (target === "concordia") {
    const db = new Database(":memory:");
    try {
      applyMigrations(db);
      return postgresBaselineStatements(db, CONCORDIA_OPTIONS);
    } finally {
      db.close();
    }
  }
  const port = await openSideDb(target, SIDE_STORE_SQLITE_MIGRATIONS[target], { path: ":memory:" });
  try {
    return postgresBaselineStatements(legacySqliteDatabase(port), SIDE_OPTIONS[target]);
  } finally {
    await port.close();
  }
}
