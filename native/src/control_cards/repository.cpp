// Domain: control-cards
#include "control_cards/repository.hpp"

#include "shared/text.hpp"

#include <set>
#include <stdexcept>

namespace concordia::control_cards {

using lapilli::sqlite::Statement;

const char* card_state_name(CardState state) {
	switch (state) {
	case CardState::open: return "open";
	case CardState::closed: return "closed";
	case CardState::discarded: return "discarded";
	}
	return "open";
}

std::optional<CardState> parse_card_state(std::string_view text) {
	if (text == "open") return CardState::open;
	if (text == "closed") return CardState::closed;
	if (text == "discarded") return CardState::discarded;
	return std::nullopt;
}

const char* card_kind_name(CardKind kind) {
	return kind == CardKind::human_action ? "human_action" : "human_judgment";
}

namespace {

constexpr const char* kColumns =
	"id, source_kind, source_key, card_kind, summary, human_action, session_id, project, link, state, raised_at, "
	"closed_at, close_reason, discarded_at, discard_reason, priority, assignee, remind_at, reminder_text, card_group, "
	"triaged_by, triaged_at, owner_user_id, created_at, updated_at";

ControlCard read_card(const Statement& s) {
	ControlCard c;
	c.id = s.column_text(0);
	c.source_kind = s.column_text(1);
	c.source_key = s.column_text(2);
	c.card_kind = s.column_text(3) == "human_action" ? CardKind::human_action : CardKind::human_judgment;
	c.summary = s.column_text(4);
	c.human_action = s.column_optional<std::string>(5);
	c.session_id = s.column_optional<std::string>(6);
	c.project = s.column_optional<std::string>(7);
	c.link = s.column_optional<std::string>(8);
	c.state = parse_card_state(s.column_text(9)).value_or(CardState::open);
	c.raised_at = s.column_int64(10);
	c.closed_at = s.column_optional<std::int64_t>(11);
	c.close_reason = s.column_optional<std::string>(12);
	c.discarded_at = s.column_optional<std::int64_t>(13);
	c.discard_reason = s.column_optional<std::string>(14);
	c.priority = s.column_text(15);
	c.assignee = s.column_optional<std::string>(16);
	c.remind_at = s.column_optional<std::int64_t>(17);
	c.reminder_text = s.column_optional<std::string>(18);
	c.card_group = s.column_optional<std::string>(19);
	c.triaged_by = s.column_optional<std::string>(20);
	c.triaged_at = s.column_optional<std::int64_t>(21);
	c.owner_user_id = s.column_optional<std::string>(22);
	c.created_at = s.column_int64(23);
	c.updated_at = s.column_int64(24);
	return c;
}

std::string select(std::string_view where) {
	return std::string("SELECT ") + kColumns + " FROM control_cards " + std::string(where);
}

} // namespace

ControlCardRepository::ControlCardRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::vector<ControlCard> ControlCardRepository::query_locked(std::string_view sql, const std::optional<std::string>& arg, std::optional<std::int64_t> limit) {
	auto stmt = db_.prepare(sql);
	int index = 0;
	if (arg) stmt.bind(++index, *arg);
	if (limit) stmt.bind(++index, *limit);
	std::vector<ControlCard> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_card(s)); });
	return out;
}

std::optional<ControlCard> ControlCardRepository::find_locked(const std::string& id) {
	auto stmt = db_.prepare(select("WHERE id = ?"));
	stmt.bind_all(id);
	return stmt.first(read_card);
}

std::optional<ControlCard> ControlCardRepository::find_by_source_locked(const std::string& kind, const std::string& key) {
	auto stmt = db_.prepare(select("WHERE source_kind = ? AND source_key = ?"));
	stmt.bind_all(kind, key);
	return stmt.first(read_card);
}

std::optional<ControlCard> ControlCardRepository::find(const std::string& id) {
	const std::lock_guard lock(mutex_);
	return find_locked(id);
}

std::optional<ControlCard> ControlCardRepository::find_by_source(const std::string& kind, const std::string& key) {
	const std::lock_guard lock(mutex_);
	return find_by_source_locked(kind, key);
}

std::vector<ControlCard> ControlCardRepository::list_open() {
	const std::lock_guard lock(mutex_);
	return query_locked(select("WHERE state = 'open' ORDER BY raised_at ASC, id ASC"), std::nullopt, std::nullopt);
}

std::vector<ControlCard> ControlCardRepository::list_open_by_kind_prefix(const std::string& prefix) {
	const std::lock_guard lock(mutex_);
	//LIKE はワイルドカードを含みうるので substr で比べる
	return query_locked(select("WHERE state = 'open' AND substr(source_kind, 1, length(?1)) = ?1 ORDER BY raised_at ASC, id ASC"), prefix, std::nullopt);
}

std::vector<ControlCard> ControlCardRepository::list(std::optional<CardState> state, std::int64_t limit) {
	const std::lock_guard lock(mutex_);
	const auto open = [this] { return query_locked(select("WHERE state = 'open' ORDER BY raised_at ASC, id ASC"), std::nullopt, std::nullopt); };
	const auto closed = [this, limit] { return query_locked(select("WHERE state = 'closed' ORDER BY closed_at DESC LIMIT ?"), std::nullopt, limit); };
	if (state == CardState::open) return open();
	if (state == CardState::closed) return closed();
	if (state == CardState::discarded) {
		return query_locked(select("WHERE state = 'discarded' ORDER BY discarded_at DESC, id ASC LIMIT ?"), std::nullopt, limit);
	}
	auto out = open();
	for (auto& card : closed()) out.push_back(std::move(card));
	return out;
}

std::int64_t ControlCardRepository::count_discarded() {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT COUNT(*) FROM control_cards WHERE state = 'discarded'");
	return stmt.first([](const Statement& s) { return s.column_int64(0); }).value_or(0);
}

ControlCard ControlCardRepository::open(const std::string& id, const CardSourceItem& item, std::int64_t now) {
	bool opened = false;
	ControlCard card;
	{
		const std::lock_guard lock(mutex_);
		card = open_locked(id, item, now, opened);
	}
	//知らせの失敗でカードの記録を失敗にしない
	if (opened && opened_listener_) {
		try {
			opened_listener_(card);
		} catch (...) {
		}
	}
	return card;
}

void ControlCardRepository::set_opened_listener(std::function<void(const ControlCard&)> listener) {
	opened_listener_ = std::move(listener);
}

ControlCard ControlCardRepository::open_locked(const std::string& id, const CardSourceItem& item, std::int64_t now, bool& opened) {
	lapilli::sqlite::Transaction tx(db_);
	if (auto existing = find_by_source_locked(item.source_kind, item.source_key)) {
		if (existing->state != CardState::closed) return *existing;
		auto stmt = db_.prepare(
			"UPDATE control_cards SET state = 'open', summary = ?, link = ?, closed_at = NULL, close_reason = NULL, "
			"human_action = COALESCE(?, human_action), owner_user_id = ?, remind_at = ?, updated_at = ? WHERE id = ?");
		stmt.bind_all(item.summary, item.link, item.human_action, item.owner_user_id, now + kDefaultRemindAfterMs, now, existing->id);
		stmt.run();
		auto card = find_locked(existing->id);
		tx.commit();
		opened = true;
		return *card;
	}
	auto stmt = db_.prepare(
		"INSERT INTO control_cards (id, source_kind, source_key, card_kind, summary, human_action, session_id, project, link, state, "
		"raised_at, priority, remind_at, owner_user_id, created_at, updated_at) "
		"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'open', ?, 'normal', ?, ?, ?, ?)");
	stmt.bind_all(id, item.source_kind, item.source_key, std::string(card_kind_name(item.card_kind)), item.summary, item.human_action,
		item.session_id, item.project, item.link, item.raised_at, now + kDefaultRemindAfterMs, item.owner_user_id, now, now);
	stmt.run();
	auto card = find_locked(id);
	tx.commit();
	if (!card) throw std::logic_error("control card vanished after insert");
	opened = true;
	return *card;
}

void ControlCardRepository::refresh(const std::string& id, const CardSourceItem& item, std::int64_t now) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(
		"UPDATE control_cards SET summary = ?, link = ?, human_action = COALESCE(?, human_action), card_kind = ?, owner_user_id = ?, "
		"updated_at = ? WHERE id = ? AND state = 'open'");
	stmt.bind_all(item.summary, item.link, item.human_action, std::string(card_kind_name(item.card_kind)), item.owner_user_id, now, id);
	stmt.run();
}

bool ControlCardRepository::close(const std::string& id, const std::string& reason, std::int64_t now) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE control_cards SET state = 'closed', closed_at = ?, close_reason = ?, updated_at = ? WHERE id = ? AND state = 'open'");
	stmt.bind_all(now, reason, now, id);
	return stmt.run().changes == 1;
}

std::optional<ControlCard> ControlCardRepository::triage(const std::string& id, const CardTriagePatch& patch, const std::string& triaged_by,
	std::int64_t now) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	const auto current = find_locked(id);
	if (!current || current->state != CardState::open) return std::nullopt;
	auto next = *current;
	if (patch.priority) next.priority = *patch.priority;
	if (patch.assignee) next.assignee = *patch.assignee;
	if (patch.remind_at) next.remind_at = *patch.remind_at;
	if (patch.reminder_text) next.reminder_text = *patch.reminder_text;
	if (patch.card_group) next.card_group = *patch.card_group;
	auto stmt = db_.prepare(
		"UPDATE control_cards SET priority = ?, assignee = ?, remind_at = ?, reminder_text = ?, card_group = ?, "
		"human_action = COALESCE(NULLIF(human_action, ''), ?), triaged_by = ?, triaged_at = ?, updated_at = ? WHERE id = ? AND state = 'open'");
	stmt.bind_all(next.priority, next.assignee, next.remind_at, next.reminder_text, next.card_group, patch.human_action, triaged_by, now, now, id);
	stmt.run();
	auto card = find_locked(id);
	tx.commit();
	return card;
}

void ControlCardRepository::reschedule(const std::string& id, std::int64_t remind_at, std::int64_t now) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE control_cards SET remind_at = ?, updated_at = ? WHERE id = ? AND state = 'open'");
	stmt.bind_all(remind_at, now, id);
	stmt.run();
}

std::optional<std::int64_t> ControlCardRepository::last_reminder_at(const std::string& card_id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT MAX(sent_at) FROM control_card_reminders WHERE card_id = ?");
	stmt.bind_all(card_id);
	auto row = stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_optional<std::int64_t>(0); });
	return row ? *row : std::nullopt;
}

void ControlCardRepository::record_reminder(const std::string& card_id, std::int64_t sent_at, const std::string& channel, const std::string& text) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("INSERT INTO control_card_reminders (card_id, sent_at, channel, text) VALUES (?, ?, ?, ?)");
	stmt.bind_all(card_id, sent_at, channel, text);
	stmt.run();
}

std::size_t ControlCardRepository::reminder_count(const std::string& card_id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT COUNT(*) FROM control_card_reminders WHERE card_id = ?");
	stmt.bind_all(card_id);
	auto row = stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_int64(0); });
	return static_cast<std::size_t>(row.value_or(0));
}

HumanCardUpdate triage_card(ControlCardRepository& repo, const std::string& id, const CardTriagePatch& patch, const std::string& actor,
	std::int64_t now, bool by_ai) {
	using Kind = HumanCardUpdate::Kind;
	const auto card = repo.find(id);
	if (!card) return {Kind::not_found, std::nullopt};
	auto updated = card->state == CardState::open ? repo.triage(id, patch, (by_ai ? "ai:" : "human:") + shared::clip_text(actor, 100), now) : std::nullopt;
	if (!updated) return {Kind::closed, std::nullopt};
	return {Kind::updated, std::move(updated)};
}

HumanCardUpdate mark_card_done(ControlCardRepository& repo, const std::string& id, const std::string& actor, std::int64_t now,
	const std::function<bool(const std::string& source_key)>& has_proposal) {
	using Kind = HumanCardUpdate::Kind;
	const auto card = repo.find(id);
	if (!card) return {Kind::not_found, std::nullopt};
	if (card->state != CardState::open) return {Kind::closed, std::nullopt};
	if (card->source_kind == "kaizen-proposal" && has_proposal && has_proposal(card->source_key)) return {Kind::not_owned, std::nullopt};
	std::string reason;
	if (card->source_kind == "kaizen-proposal") reason = "human:" + shared::clip_text(actor, 100);
	else if (card->source_kind == "human-command") reason = "done_by:" + shared::clip_text(actor, 100);
	else return {Kind::not_owned, std::nullopt};
	if (!repo.close(id, reason, now)) return {Kind::closed, std::nullopt};
	return {Kind::updated, repo.find(id)};
}

SourceSyncResult sync_source_cards(ControlCardRepository& repo, const std::string& source_kind, const std::vector<CardSourceItem>& items,
	const std::function<std::string()>& new_id, std::int64_t now, const std::string& close_reason) {
	SourceSyncResult result;
	std::set<std::string> listed;
	for (const auto& item : items) {
		listed.insert(item.source_key);
		const auto existing = repo.find_by_source(source_kind, item.source_key);
		if (!existing || existing->state == CardState::closed) {
			repo.open(new_id(), item, now);
			++result.opened;
		} else if (existing->state == CardState::open) {
			repo.refresh(existing->id, item, now);
			++result.refreshed;
		}
	}
	for (const auto& card : repo.list_open_by_kind_prefix(source_kind)) {
		if (card.source_kind != source_kind || listed.count(card.source_key) > 0) continue;
		if (repo.close(card.id, close_reason, now)) ++result.closed;
	}
	return result;
}

} // namespace concordia::control_cards
