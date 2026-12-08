import type { NumberedMigration } from "./migrator.js";

/**
 * 組織キー予算の表 (spec/feature/org-key-budget.md SPEC-CC-ORG-KEY-BUDGET §10.1)。
 *
 * - 本文 (相談の中身) と生の platform ID はどの表にも持たない (CC-OKB-INV-07)。 依頼者は管制ごとの鍵の HMAC と鍵の版だけ。
 * - 鍵の値は DB に持たない (`org_budget_hmac_keys` は版の状態だけ)。
 * - 費用は整数の micro-USD (1 USD = 1,000,000)。 日・月の鍵は日本時間 (`YYYY-MM-DD` / `YYYY-MM`)。
 * - 段の鍵は `org:<vendor>`・`company:<id>`・`person:<id>`・`self`。
 * - 依頼者の行は会社ごと (同じ ID でも、 別の会社の受付から来れば別の行。 §5.2 の「その会社に新しい行を作る」)。
 * - `org_budget_switches` は組織の停止スイッチ (§7.3) を持つ (§10.1 の表に足した 1 つ)。
 */
export const orgBudgetMigration: NumberedMigration = {
  version: 175,
  name: "org-key-budget",
  source: "org_budget_* tables for the org key budget (SPEC-CC-ORG-KEY-BUDGET §10.1) v1",
  up(db) {
    db.exec(`CREATE TABLE org_budget_limits (
      tier_key                   TEXT PRIMARY KEY,
      day_set                    INTEGER NOT NULL DEFAULT 0,
      day_micro_usd              INTEGER,
      day_turns                  INTEGER,
      month_set                  INTEGER NOT NULL DEFAULT 0,
      month_micro_usd            INTEGER,
      month_turns                INTEGER,
      session_set                INTEGER NOT NULL DEFAULT 0,
      session_micro_usd          INTEGER,
      session_turns              INTEGER,
      reserve_micro_usd          INTEGER,
      verified_set               INTEGER NOT NULL DEFAULT 0,
      verified_day_micro_usd     INTEGER,
      verified_day_turns         INTEGER,
      verified_month_micro_usd   INTEGER,
      verified_month_turns       INTEGER,
      newcomer_set               INTEGER NOT NULL DEFAULT 0,
      newcomer_day_micro_usd     INTEGER,
      newcomer_day_turns         INTEGER,
      newcomer_month_micro_usd   INTEGER,
      newcomer_month_turns       INTEGER,
      max_sessions               INTEGER,
      max_sessions_per_person    INTEGER,
      max_new_requesters_per_day INTEGER,
      updated_at                 INTEGER NOT NULL
    );
    CREATE TABLE org_budget_people (
      id           TEXT PRIMARY KEY,
      company_id   TEXT NOT NULL,
      display_name TEXT NOT NULL DEFAULT '',
      verified     INTEGER NOT NULL DEFAULT 0,
      created_at   INTEGER NOT NULL,
      created_day  TEXT NOT NULL,
      last_used_at INTEGER NOT NULL
    );
    CREATE INDEX idx_org_budget_people_company_day ON org_budget_people(company_id, created_day);
    CREATE INDEX idx_org_budget_people_last_used ON org_budget_people(last_used_at);
    CREATE TABLE org_budget_person_links (
      id          TEXT PRIMARY KEY,
      person_id   TEXT NOT NULL REFERENCES org_budget_people(id) ON DELETE CASCADE,
      platform    TEXT NOT NULL CHECK (platform IN ('discord', 'slack')),
      hmac        TEXT NOT NULL,
      key_version INTEGER NOT NULL,
      created_at  INTEGER NOT NULL,
      updated_at  INTEGER NOT NULL,
      UNIQUE (person_id, hmac)
    );
    CREATE INDEX idx_org_budget_person_links_hmac ON org_budget_person_links(hmac);
    CREATE INDEX idx_org_budget_person_links_version ON org_budget_person_links(key_version);
    CREATE TABLE org_budget_reservations (
      id                    TEXT PRIMARY KEY,
      created_at            INTEGER NOT NULL,
      expires_at            INTEGER NOT NULL,
      session_id            TEXT,
      launch_kind           TEXT NOT NULL CHECK (launch_kind IN ('consult', 'self')),
      vendor                TEXT NOT NULL,
      model                 TEXT NOT NULL,
      org_tier              TEXT NOT NULL,
      company_tier          TEXT NOT NULL,
      subject_tier          TEXT NOT NULL,
      day_key               TEXT NOT NULL,
      month_key             TEXT NOT NULL,
      micro_usd             INTEGER NOT NULL,
      turns                 INTEGER NOT NULL,
      price_version         TEXT NOT NULL,
      requester_hmac        TEXT,
      requester_key_version INTEGER
    );
    CREATE INDEX idx_org_budget_reservations_expires ON org_budget_reservations(expires_at);
    CREATE TABLE org_budget_ledger (
      id                    TEXT PRIMARY KEY,
      at                    INTEGER NOT NULL,
      reserved_at           INTEGER NOT NULL,
      session_id            TEXT,
      launch_kind           TEXT NOT NULL CHECK (launch_kind IN ('consult', 'self')),
      vendor                TEXT NOT NULL,
      model                 TEXT NOT NULL,
      org_tier              TEXT NOT NULL,
      company_tier          TEXT NOT NULL,
      subject_tier          TEXT NOT NULL,
      day_key               TEXT NOT NULL,
      month_key             TEXT NOT NULL,
      input_tokens          INTEGER NOT NULL DEFAULT 0,
      cache_read_tokens     INTEGER NOT NULL DEFAULT 0,
      cache_write_5m_tokens INTEGER NOT NULL DEFAULT 0,
      cache_write_1h_tokens INTEGER NOT NULL DEFAULT 0,
      output_tokens         INTEGER NOT NULL DEFAULT 0,
      web_search_requests   INTEGER NOT NULL DEFAULT 0,
      web_fetch_requests    INTEGER NOT NULL DEFAULT 0,
      micro_usd             INTEGER NOT NULL,
      turns                 INTEGER NOT NULL,
      reserved_micro_usd    INTEGER NOT NULL,
      price_version         TEXT NOT NULL,
      estimated             INTEGER NOT NULL DEFAULT 0,
      requester_hmac        TEXT,
      requester_key_version INTEGER
    );
    CREATE INDEX idx_org_budget_ledger_at ON org_budget_ledger(at);
    CREATE INDEX idx_org_budget_ledger_month ON org_budget_ledger(month_key);
    CREATE INDEX idx_org_budget_ledger_session ON org_budget_ledger(session_id);
    CREATE TABLE org_budget_usage (
      tier_key           TEXT NOT NULL,
      period_kind        TEXT NOT NULL CHECK (period_kind IN ('day', 'month', 'session')),
      period_key         TEXT NOT NULL,
      settled_micro_usd  INTEGER NOT NULL DEFAULT 0,
      settled_turns      INTEGER NOT NULL DEFAULT 0,
      reserved_micro_usd INTEGER NOT NULL DEFAULT 0,
      reserved_turns     INTEGER NOT NULL DEFAULT 0,
      updated_at         INTEGER NOT NULL,
      PRIMARY KEY (tier_key, period_kind, period_key)
    );
    CREATE TABLE org_budget_refusals (
      id             INTEGER PRIMARY KEY AUTOINCREMENT,
      bucket_start   INTEGER NOT NULL,
      reason         TEXT NOT NULL,
      stage          TEXT NOT NULL CHECK (stage IN ('launch', 'call')),
      tier_key       TEXT,
      company_id     TEXT,
      requester_hmac TEXT NOT NULL DEFAULT '',
      session_id     TEXT,
      count          INTEGER NOT NULL DEFAULT 1,
      first_at       INTEGER NOT NULL,
      last_at        INTEGER NOT NULL,
      UNIQUE (bucket_start, reason, stage, requester_hmac)
    );
    CREATE INDEX idx_org_budget_refusals_last ON org_budget_refusals(last_at);
    CREATE TABLE org_budget_notices (
      tier_key    TEXT NOT NULL,
      period_kind TEXT NOT NULL CHECK (period_kind IN ('day', 'month')),
      period_key  TEXT NOT NULL,
      threshold   REAL NOT NULL,
      notified_at INTEGER NOT NULL,
      PRIMARY KEY (tier_key, period_kind, period_key, threshold)
    );
    CREATE TABLE org_budget_admin_log (
      id          INTEGER PRIMARY KEY AUTOINCREMENT,
      at          INTEGER NOT NULL,
      action      TEXT NOT NULL,
      target      TEXT NOT NULL DEFAULT '',
      before_json TEXT,
      after_json  TEXT,
      reason      TEXT NOT NULL DEFAULT ''
    );
    CREATE INDEX idx_org_budget_admin_log_at ON org_budget_admin_log(at);
    CREATE TABLE org_budget_hmac_keys (
      version    INTEGER PRIMARY KEY,
      state      TEXT NOT NULL CHECK (state IN ('active', 'retiring', 'retired', 'leaked')),
      created_at INTEGER NOT NULL,
      updated_at INTEGER NOT NULL
    );
    CREATE TABLE org_budget_switches (
      name       TEXT PRIMARY KEY,
      enabled    INTEGER NOT NULL,
      reason     TEXT NOT NULL DEFAULT '',
      updated_at INTEGER NOT NULL
    );`);
  },
};
