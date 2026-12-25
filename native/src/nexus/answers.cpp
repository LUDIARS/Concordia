// Domain: nexus-intake
// @spec Nexus → Cc の観測とカードの受け口 (v1) / 4. カードへの持ち主の回答 (Cc → Nexus)
#include "nexus/answers.hpp"

#include <stdexcept>

namespace concordia::nexus {

using lapilli::sqlite::Statement;

namespace {

constexpr const char* kCreate = R"SQL(
CREATE TABLE nexus_card_answers (
  answer_id     TEXT PRIMARY KEY,
  card_id       TEXT NOT NULL,
  site_id       TEXT NOT NULL,
  nexus_card_id TEXT NOT NULL,
  answer        TEXT NOT NULL,
  answered_by   TEXT NOT NULL,
  answered_at   INTEGER NOT NULL,
  delivered_at  INTEGER
);
CREATE INDEX nexus_card_answers_pending ON nexus_card_answers(site_id, delivered_at, answered_at);
CREATE UNIQUE INDEX nexus_card_answers_one_pending ON nexus_card_answers(card_id) WHERE delivered_at IS NULL;
)SQL";

constexpr const char* kColumns = "answer_id, card_id, site_id, nexus_card_id, answer, answered_by, answered_at, delivered_at";

CardAnswer read_answer(const Statement& s) {
	CardAnswer a;
	a.answer_id = s.column_text(0);
	a.card_id = s.column_text(1);
	a.site_id = s.column_text(2);
	a.nexus_card_id = s.column_text(3);
	a.answer = s.column_text(4);
	a.answered_by = s.column_text(5);
	a.answered_at = s.column_int64(6);
	a.delivered_at = s.column_optional<std::int64_t>(7);
	return a;
}

} // namespace

void ensure_answer_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	if (db.table_columns("nexus_card_answers").empty()) db.exec(kCreate);
	tx.commit();
}

AnswerRepository::AnswerRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

CardAnswer AnswerRepository::put(const std::string& card_id, const std::string& site_id, const std::string& nexus_card_id,
	const std::string& answer, const std::string& answered_by, std::int64_t now, const std::function<std::string()>& new_id) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto find = db_.prepare(std::string("SELECT ") + kColumns + " FROM nexus_card_answers WHERE card_id = ? AND delivered_at IS NULL");
	find.bind_all(card_id);
	const auto existing = find.first(read_answer);
	std::string answer_id;
	if (existing) {
		//拠点が前の答えを取りに来た後で、受け取りの知らせがまだのことがある。中身が変わったら ID も変え、前の答えの受け取りが新しい答えに付かないようにする
		const bool same = existing->answer == answer && existing->answered_by == answered_by;
		answer_id = same ? existing->answer_id : new_id();
		auto update = db_.prepare("UPDATE nexus_card_answers SET answer_id = ?, answer = ?, answered_by = ?, answered_at = ? WHERE answer_id = ?");
		update.bind_all(answer_id, answer, answered_by, now, existing->answer_id);
		update.run();
	} else {
		answer_id = new_id();
		auto insert = db_.prepare(
			"INSERT INTO nexus_card_answers(answer_id, card_id, site_id, nexus_card_id, answer, answered_by, answered_at) VALUES (?, ?, ?, ?, ?, ?, ?)");
		insert.bind_all(answer_id, card_id, site_id, nexus_card_id, answer, answered_by, now);
		insert.run();
	}
	tx.commit();
	return CardAnswer{answer_id, card_id, site_id, nexus_card_id, answer, answered_by, now, std::nullopt};
}

std::vector<CardAnswer> AnswerRepository::pending(const std::string& site_id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string("SELECT ") + kColumns +
		" FROM nexus_card_answers WHERE site_id = ? AND delivered_at IS NULL ORDER BY answered_at, answer_id LIMIT ?");
	stmt.bind_all(site_id, static_cast<std::int64_t>(kAnswerBatch));
	std::vector<CardAnswer> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_answer(s)); });
	return out;
}

std::optional<CardAnswer> AnswerRepository::latest(const std::string& site_id, const std::string& nexus_card_id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string("SELECT ") + kColumns + " FROM nexus_card_answers WHERE site_id = ? AND nexus_card_id = ? ORDER BY answered_at DESC, rowid DESC LIMIT 1");
	stmt.bind_all(site_id, nexus_card_id);
	return stmt.first(read_answer);
}

std::size_t AnswerRepository::ack(const std::string& site_id, const std::vector<std::string>& answer_ids, std::int64_t now) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	std::size_t acked = 0;
	for (const auto& id : answer_ids) {
		auto stmt = db_.prepare("UPDATE nexus_card_answers SET delivered_at = ? WHERE answer_id = ? AND site_id = ? AND delivered_at IS NULL");
		stmt.bind_all(now, id, site_id);
		acked += static_cast<std::size_t>(stmt.run().changes);
	}
	tx.commit();
	return acked;
}

} // namespace concordia::nexus
