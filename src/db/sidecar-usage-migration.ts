import type { NumberedMigration } from "./migrator.js";

/**
 * Astra With Sidecar の消費記録 (spec/feature/astra-with-sidecar.md §費用の根拠と評価)。
 * response ID 単位で重複排除し、cached / 非 cached input・output・compact を分けて持つ。
 * (provider, response_id) が主キーなので、同じ応答の再送は二重に数えない。
 */
export const sidecarUsageMigration: NumberedMigration = {
  version: 191,
  name: "sidecar-usage-records",
  source: "sidecar provider usage records with response-id dedupe v1",
  up(db) {
    db.exec(`
      CREATE TABLE sidecar_usage_records (
        provider              TEXT NOT NULL,
        response_id           TEXT NOT NULL,
        parent_session_id     TEXT NOT NULL,
        run_id                TEXT,
        kind                  TEXT NOT NULL CHECK(kind IN ('parent', 'sidecar', 'classifier', 'compact')),
        model                 TEXT NOT NULL,
        uncached_input_tokens INTEGER NOT NULL CHECK(uncached_input_tokens >= 0),
        cached_input_tokens   INTEGER NOT NULL CHECK(cached_input_tokens >= 0),
        output_tokens         INTEGER NOT NULL CHECK(output_tokens >= 0),
        created_at            INTEGER NOT NULL,
        PRIMARY KEY (provider, response_id)
      );
      CREATE INDEX idx_sidecar_usage_parent
        ON sidecar_usage_records(parent_session_id, created_at DESC);
    `);
  },
};
