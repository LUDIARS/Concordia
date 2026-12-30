// Domain: control-cards
#include "control_cards/schema.hpp"

#include <algorithm>
#include <vector>

namespace concordia::control_cards {

namespace {

constexpr const char* kCreate = R"SQL(
CREATE TABLE control_cards (
  id             TEXT PRIMARY KEY,
  source_kind    TEXT NOT NULL,
  source_key     TEXT NOT NULL,
  card_kind      TEXT NOT NULL CHECK (card_kind IN ('human_action', 'human_judgment')),
  summary        TEXT NOT NULL,
  session_id     TEXT,
  project        TEXT,
  link           TEXT,
  state          TEXT NOT NULL CHECK (state IN ('open', 'closed', 'discarded')),
  raised_at      INTEGER NOT NULL,
  closed_at      INTEGER,
  close_reason   TEXT,
  discarded_at   INTEGER,
  discard_reason TEXT CHECK (discard_reason IS NULL OR discard_reason IN ('session_inactive', 'session_unresolved')),
  priority       TEXT NOT NULL DEFAULT 'normal' CHECK (priority IN ('high', 'normal', 'low')),
  assignee       TEXT,
  remind_at      INTEGER,
  reminder_text  TEXT,
  card_group     TEXT,
  triaged_by     TEXT,
  triaged_at     INTEGER,
  created_at     INTEGER NOT NULL,
  updated_at     INTEGER NOT NULL,
  human_action   TEXT,
  owner_user_id  TEXT,
  UNIQUE (source_kind, source_key)
);
CREATE INDEX control_cards_state ON control_cards(state, raised_at);
CREATE INDEX control_cards_session ON control_cards(session_id);
)SQL";

constexpr const char* kCreateReminders = R"SQL(
CREATE TABLE control_card_reminders (
  id      INTEGER PRIMARY KEY,
  card_id TEXT NOT NULL,
  sent_at INTEGER NOT NULL,
  channel TEXT NOT NULL,
  text    TEXT NOT NULL
);
CREATE INDEX control_card_reminders_card ON control_card_reminders(card_id, sent_at DESC);
)SQL";

const std::vector<std::string> kRequired = {
	"id", "source_kind", "source_key", "card_kind", "summary", "session_id", "project", "link", "state",
	"raised_at", "closed_at", "close_reason", "discarded_at", "discard_reason", "priority", "assignee",
	"remind_at", "reminder_text", "card_group", "triaged_by", "triaged_at", "created_at", "updated_at", "human_action",
};

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	auto columns = db.table_columns("control_cards");
	if (columns.empty()) {
		db.exec(kCreate);
	} else {
		std::string missing;
		for (const auto& name : kRequired) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		//古い形の表を勝手に作り直さない (TS 版の移行 156〜161 を先に当てる)
		if (!missing.empty()) throw SchemaError("control_cards lacks columns: " + missing + " (apply the TS migrations up to 161 first)");
		if (std::find(columns.begin(), columns.end(), "owner_user_id") == columns.end()) {
			db.exec("ALTER TABLE control_cards ADD COLUMN owner_user_id TEXT");
		}
	}
	if (db.table_columns("control_card_reminders").empty()) db.exec(kCreateReminders);
	tx.commit();
}

} // namespace concordia::control_cards
