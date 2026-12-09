import type { NumberedMigration } from "./migrator.js";

/**
 * 相談を止めた依頼者の印を HMAC で持つ表 (spec/feature/org-key-budget.md SPEC-CC-ORG-KEY-BUDGET §10.3・§10.4・D12)。
 *
 * - 依頼者は組織キー予算と同じ管制の鍵の HMAC と鍵の版で持つ (生の platform ID を持たない。 CC-OKB-INV-07)。
 * - `reason_kind` は理由の種類。 `policy_violation` (規約違反) の印だけは、 人ごとの削除の後も HMAC と種類を
 *   止めた日から期限 (既定 1 年) まで残す (持ち主の判断 D12)。 そのとき理由の文 (`reason`) は消し、 `erased_at` に削除の時刻を残す。
 * - 生の ID で持っていた旧い表 (`consult_requester_blocks`、 移行 174) は、 鍵がある起動のときに HMAC の印へ移して行を消す
 *   (移行の中では鍵を読めないので、 起動時に移す)。 移した印の種類は分からないので `other` にする。
 * - 時刻は ms。
 */
export const consultRequesterBlockMarksMigration: NumberedMigration = {
  version: 176,
  name: "consult-requester-block-marks",
  source: "consult_requester_block_marks (HMAC, reason kind, retained after erasure) v1",
  up(db) {
    db.exec(`CREATE TABLE consult_requester_block_marks (
      id          INTEGER PRIMARY KEY AUTOINCREMENT,
      platform    TEXT NOT NULL CHECK (platform IN ('discord', 'slack')),
      hmac        TEXT NOT NULL,
      key_version INTEGER NOT NULL,
      reason_kind TEXT NOT NULL CHECK (reason_kind IN ('policy_violation', 'other')),
      reason      TEXT NOT NULL DEFAULT '',
      created_at  INTEGER NOT NULL,
      erased_at   INTEGER,
      UNIQUE (platform, hmac)
    );
    CREATE INDEX idx_consult_requester_block_marks_kind_created ON consult_requester_block_marks(reason_kind, created_at);
    CREATE INDEX idx_consult_requester_block_marks_version ON consult_requester_block_marks(key_version);`);
  },
};
