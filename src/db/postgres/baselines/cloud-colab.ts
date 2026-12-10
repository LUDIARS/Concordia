// 自動で作ったファイル。 手で書き換えない (tools/generate-postgres-baselines.mjs、 spec/design/db-port.md §15.7)。
// 元: 別の保管庫 cloud_colab の SQLite の台帳の最新のスキーマ。

export const CLOUD_COLAB_POSTGRES_BASELINE: readonly string[] = Object.freeze([
  `CREATE TABLE "runs" (
  "id" text,
  "fingerprint" text NOT NULL,
  "owner_scope" text NOT NULL,
  "payload" text NOT NULL,
  "active" bigint NOT NULL,
  "lease_owner" text NOT NULL,
  "lease_until" bigint NOT NULL,
  "created_at" bigint NOT NULL,
  "released_at" bigint,
  PRIMARY KEY ("id"),
  UNIQUE ("fingerprint")
)`,
  `CREATE UNIQUE INDEX "single_active_colab_run" ON "runs" ("active") WHERE active = 1`,
  `CREATE INDEX "colab_run_scope" ON "runs" ("owner_scope", "created_at" DESC)`,
  `CREATE INDEX "colab_runs_released" ON "runs" ("released_at") WHERE active = 0`,
]);
