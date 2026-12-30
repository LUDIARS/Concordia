// Domain: line-webhook-relay
#include "line_webhook/talk_links.hpp"

#include <algorithm>

namespace concordia::line_webhook {

using lapilli::sqlite::Statement;

namespace {

//TS 版 migration 144 と同じ形
constexpr const char* kCreate = R"SQL(
CREATE TABLE IF NOT EXISTS line_talk_links (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  channel    TEXT NOT NULL,
  talk_id    TEXT NOT NULL,
  service    TEXT NOT NULL,
  is_default INTEGER NOT NULL DEFAULT 0 CHECK (is_default IN (0, 1)),
  linked_at  INTEGER NOT NULL,
  UNIQUE(channel, talk_id, service)
);
CREATE INDEX IF NOT EXISTS idx_line_talk_links_talk ON line_talk_links(channel, talk_id);
)SQL";

const char* const kRequired[] = {"id", "channel", "talk_id", "service", "is_default", "linked_at"};

TalkLinkRow read_row(const Statement& s) {
	return TalkLinkRow{s.column_int64(0), s.column_text(1), s.column_text(2), s.column_text(3), s.column_int64(4) == 1, s.column_int64(5)};
}

} // namespace

SqliteTalkLinkStore::SqliteTalkLinkStore(lapilli::sqlite::Database db) : db_(std::move(db)) {
	lapilli::sqlite::Transaction tx(db_);
	const auto columns = db_.table_columns("line_talk_links");
	if (columns.empty()) {
		db_.exec(kCreate);
	} else {
		std::string missing;
		for (const char* name : kRequired) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + std::string(name);
		}
		if (!missing.empty()) throw TalkLinksSchemaError("line_talk_links lacks columns: " + missing);
	}
	tx.commit();
}

std::vector<TalkLinkRow> SqliteTalkLinkStore::list() {
	std::lock_guard lock(mutex_);
	std::vector<TalkLinkRow> rows;
	auto stmt = db_.prepare(
		"SELECT id, channel, talk_id, service, is_default, linked_at FROM line_talk_links ORDER BY channel, talk_id, linked_at, id");
	stmt.for_each([&rows](const Statement& s) { rows.push_back(read_row(s)); });
	return rows;
}

std::vector<TalkLink> SqliteTalkLinkStore::for_talk(const std::string& channel, const std::string& talk_id) {
	std::lock_guard lock(mutex_);
	std::vector<TalkLink> links;
	auto stmt = db_.prepare("SELECT service, is_default FROM line_talk_links WHERE channel = ? AND talk_id = ? ORDER BY linked_at, id");
	stmt.bind_all(channel, talk_id);
	stmt.for_each([&links](const Statement& s) { links.push_back(TalkLink{s.column_text(0), s.column_int64(1) == 1}); });
	return links;
}

void SqliteTalkLinkStore::link(const std::string& channel, const std::string& talk_id, const std::string& service, std::int64_t now) {
	std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto has = db_.prepare("SELECT 1 FROM line_talk_links WHERE channel = ? AND talk_id = ? AND is_default = 1");
	has.bind_all(channel, talk_id);
	const bool has_default = has.first([](const Statement&) { return true; }).has_value();
	auto insert = db_.prepare(
		"INSERT INTO line_talk_links (channel, talk_id, service, is_default, linked_at) VALUES (?, ?, ?, ?, ?) "
		"ON CONFLICT(channel, talk_id, service) DO NOTHING");
	insert.bind_all(channel, talk_id, service, static_cast<std::int64_t>(has_default ? 0 : 1), now);
	insert.run();
	tx.commit();
}

void SqliteTalkLinkStore::unlink(const std::string& channel, const std::string& talk_id, const std::string& service) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("DELETE FROM line_talk_links WHERE channel = ? AND talk_id = ? AND service = ?");
	stmt.bind_all(channel, talk_id, service);
	stmt.run();
}

void SqliteTalkLinkStore::clear_talk(const std::string& channel, const std::string& talk_id) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("DELETE FROM line_talk_links WHERE channel = ? AND talk_id = ?");
	stmt.bind_all(channel, talk_id);
	stmt.run();
}

bool SqliteTalkLinkStore::set_default(std::int64_t id) {
	std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto find = db_.prepare("SELECT channel, talk_id FROM line_talk_links WHERE id = ?");
	find.bind_all(id);
	const auto row = find.first([](const Statement& s) { return std::make_pair(s.column_text(0), s.column_text(1)); });
	if (!row) return false;
	auto update = db_.prepare("UPDATE line_talk_links SET is_default = CASE WHEN id = ? THEN 1 ELSE 0 END WHERE channel = ? AND talk_id = ?");
	update.bind_all(id, row->first, row->second);
	update.run();
	tx.commit();
	return true;
}

bool SqliteTalkLinkStore::remove(std::int64_t id) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("DELETE FROM line_talk_links WHERE id = ?");
	stmt.bind_all(id);
	return stmt.run().changes > 0;
}

std::vector<TalkLinkRow> MemoryTalkLinkStore::list() {
	std::lock_guard lock(mutex_);
	return rows_;
}

std::vector<TalkLink> MemoryTalkLinkStore::for_talk(const std::string& channel, const std::string& talk_id) {
	std::lock_guard lock(mutex_);
	std::vector<TalkLink> links;
	for (const auto& row : rows_) {
		if (row.channel == channel && row.talk_id == talk_id) links.push_back(TalkLink{row.service, row.is_default});
	}
	return links;
}

void MemoryTalkLinkStore::link(const std::string& channel, const std::string& talk_id, const std::string& service, std::int64_t now) {
	std::lock_guard lock(mutex_);
	bool has_default = false;
	for (const auto& row : rows_) {
		if (row.channel != channel || row.talk_id != talk_id) continue;
		if (row.service == service) return;
		has_default = has_default || row.is_default;
	}
	rows_.push_back(TalkLinkRow{next_id_++, channel, talk_id, service, !has_default, now});
}

void MemoryTalkLinkStore::unlink(const std::string& channel, const std::string& talk_id, const std::string& service) {
	std::lock_guard lock(mutex_);
	std::erase_if(rows_, [&](const TalkLinkRow& row) { return row.channel == channel && row.talk_id == talk_id && row.service == service; });
}

void MemoryTalkLinkStore::clear_talk(const std::string& channel, const std::string& talk_id) {
	std::lock_guard lock(mutex_);
	std::erase_if(rows_, [&](const TalkLinkRow& row) { return row.channel == channel && row.talk_id == talk_id; });
}

bool MemoryTalkLinkStore::set_default(std::int64_t id) {
	std::lock_guard lock(mutex_);
	const auto target = std::find_if(rows_.begin(), rows_.end(), [id](const TalkLinkRow& row) { return row.id == id; });
	if (target == rows_.end()) return false;
	const auto channel = target->channel;
	const auto talk_id = target->talk_id;
	for (auto& row : rows_) {
		if (row.channel == channel && row.talk_id == talk_id) row.is_default = row.id == id;
	}
	return true;
}

bool MemoryTalkLinkStore::remove(std::int64_t id) {
	std::lock_guard lock(mutex_);
	return std::erase_if(rows_, [id](const TalkLinkRow& row) { return row.id == id; }) > 0;
}

} // namespace concordia::line_webhook
