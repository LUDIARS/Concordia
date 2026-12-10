// 自動で作ったファイル。 手で書き換えない (tools/generate-postgres-baselines.mjs、 spec/design/db-port.md §15.7)。
// 元: 別の保管庫 cloud_observation の SQLite の台帳の最新のスキーマ。

export const CLOUD_OBSERVATION_POSTGRES_BASELINE: readonly string[] = Object.freeze([
  `CREATE TABLE "observation_runs" (
  "target" text NOT NULL,
  "attempt" text NOT NULL,
  "state" text NOT NULL,
  "revision" bigint NOT NULL,
  "updated_at" bigint NOT NULL DEFAULT 0,
  "body_cleared_at" bigint,
  PRIMARY KEY ("target", "attempt")
)`,
  `CREATE TABLE "observation_events" (
  "target" text NOT NULL,
  "attempt" text NOT NULL,
  "sequence" bigint NOT NULL,
  "event" text NOT NULL,
  PRIMARY KEY ("target", "attempt", "sequence")
)`,
  `CREATE TABLE "observation_previews" (
  "target" text NOT NULL,
  "attempt" text NOT NULL,
  "id" text NOT NULL,
  "sha" text NOT NULL,
  "name" text NOT NULL,
  "bytes" bytea NOT NULL,
  "received_at" bigint NOT NULL DEFAULT 0,
  "delivered_at" bigint,
  PRIMARY KEY ("target", "attempt", "id")
)`,
  `CREATE INDEX "observation_runs_updated" ON "observation_runs" ("updated_at")`,
  `CREATE INDEX "observation_previews_delivered" ON "observation_previews" ("delivered_at")`,
]);
