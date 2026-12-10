// 自動で作ったファイル。 手で書き換えない (tools/generate-postgres-baselines.mjs、 spec/design/db-port.md §15.7)。
// 元: 別の保管庫 cloud_aws の SQLite の台帳の最新のスキーマ。

export const CLOUD_AWS_POSTGRES_BASELINE: readonly string[] = Object.freeze([
  `CREATE TABLE "aws_runs" (
  "id" text,
  "scope" text NOT NULL,
  "target" text NOT NULL,
  "fingerprint" text NOT NULL,
  "created_at" bigint NOT NULL,
  "active" bigint NOT NULL,
  "version" bigint NOT NULL DEFAULT 0,
  "payload" text NOT NULL,
  "released_at" bigint,
  PRIMARY KEY ("id"),
  UNIQUE ("fingerprint")
)`,
  `CREATE TABLE "aws_proposals" (
  "id" text,
  "session" text NOT NULL,
  "scope" text NOT NULL,
  "expires_at" bigint NOT NULL,
  "payload" text NOT NULL,
  PRIMARY KEY ("id")
)`,
  `CREATE UNIQUE INDEX "aws_one_active_target" ON "aws_runs" ("target") WHERE active = 1`,
  `CREATE INDEX "aws_runs_scope" ON "aws_runs" ("scope", "created_at" DESC)`,
  `CREATE INDEX "aws_runs_released" ON "aws_runs" ("released_at") WHERE active = 0`,
  `CREATE INDEX "aws_proposals_expires" ON "aws_proposals" ("expires_at")`,
]);
