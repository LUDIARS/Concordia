import type { NumberedMigration } from "./migrator.js";

/**
 * API で動かす相談の受付の控えと、 相談を止めた依頼者の一覧 (spec/feature/separate-account-session.md §4)。
 *
 * - `consult_intake_vouchers`: Discord / Slack の受付が確かめた依頼者 ID・子会社 ID を、 Cc の内部の起動要求へ渡す控え。
 *   起動の HTTP 要求は控えの ID だけを運び、 Cc は控えの中身 (受付が確かめた値) で依頼者を決める。 1 回だけ使え、
 *   期限 (数分) を過ぎたものは使えない。 本文は持たない。
 * - `consult_requester_blocks`: 管理者が相談を止めた依頼者。 止めた依頼者には定型文だけを返す。
 */
export const consultIntakeMigration: NumberedMigration = {
  version: 174,
  name: "consult-intake-control",
  source: "consult_intake_vouchers and consult_requester_blocks v1",
  up(db) {
    db.exec(`CREATE TABLE consult_intake_vouchers (
      id            TEXT PRIMARY KEY,
      platform      TEXT NOT NULL,
      requester_id  TEXT NOT NULL,
      subsidiary_id TEXT,
      guild_id      TEXT,
      channel_id    TEXT,
      created_at    INTEGER NOT NULL,
      expires_at    INTEGER NOT NULL,
      redeemed_at   INTEGER
    );
    CREATE INDEX idx_consult_intake_vouchers_expires ON consult_intake_vouchers(expires_at);
    CREATE TABLE consult_requester_blocks (
      platform     TEXT NOT NULL,
      requester_id TEXT NOT NULL,
      reason       TEXT NOT NULL DEFAULT '',
      created_at   INTEGER NOT NULL,
      PRIMARY KEY (platform, requester_id)
    );`);
  },
};
