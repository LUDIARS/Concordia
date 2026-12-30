// Domain: control-cards
// 管制カードの表と保存 (TS 版 repository.ts と同じ開け閉め)
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>

using namespace concordia::control_cards;
using lapilli::sqlite::Database;

namespace {

Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

ControlCardRepository fresh_repo() {
	auto db = memory_db();
	ensure_schema(db);
	return ControlCardRepository(std::move(db));
}

CardSourceItem item(const std::string& key = "task:1", const std::string& kind = "hub:actio") {
	CardSourceItem i;
	i.source_kind = kind;
	i.source_key = key;
	i.card_kind = CardKind::human_judgment;
	i.summary = "仕様の選択が要る";
	i.raised_at = 1000;
	i.link = "https://example.test/1";
	return i;
}

} // namespace

LAPILLI_TEST("表が無ければ TS 版と同じ形で作り、owner_user_id も持つ") {
	auto db = memory_db();
	ensure_schema(db);
	const auto columns = db.table_columns("control_cards");
	LAPILLI_CHECK(std::find(columns.begin(), columns.end(), "human_action") != columns.end());
	LAPILLI_CHECK(std::find(columns.begin(), columns.end(), "owner_user_id") != columns.end());
	LAPILLI_CHECK(!db.table_columns("control_card_reminders").empty());
	//2 回目は何もしない
	ensure_schema(db);
}

LAPILLI_TEST("TS 版の表 (owner_user_id 無し) には列を足し、既存の行を残す") {
	auto db = memory_db();
	db.exec(R"(CREATE TABLE control_cards (id TEXT PRIMARY KEY, source_kind TEXT NOT NULL, source_key TEXT NOT NULL,
		card_kind TEXT NOT NULL, summary TEXT NOT NULL, session_id TEXT, project TEXT, link TEXT, state TEXT NOT NULL,
		raised_at INTEGER NOT NULL, closed_at INTEGER, close_reason TEXT, discarded_at INTEGER, discard_reason TEXT,
		priority TEXT NOT NULL DEFAULT 'normal', assignee TEXT, remind_at INTEGER, reminder_text TEXT, card_group TEXT,
		triaged_by TEXT, triaged_at INTEGER, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, human_action TEXT,
		UNIQUE (source_kind, source_key));
		INSERT INTO control_cards (id, source_kind, source_key, card_kind, summary, state, raised_at, created_at, updated_at)
		VALUES ('old', 'human-wait', 's1', 'human_judgment', 'x', 'open', 1, 1, 1);)");
	ensure_schema(db);
	ControlCardRepository repo(std::move(db));
	const auto old = repo.find("old");
	LAPILLI_CHECK(old.has_value());
	LAPILLI_CHECK(!old->owner_user_id.has_value());
}

LAPILLI_TEST("古い形の表は作り直さずに止める") {
	auto db = memory_db();
	db.exec("CREATE TABLE control_cards (id TEXT PRIMARY KEY, summary TEXT)");
	LAPILLI_CHECK_THROWS_AS(ensure_schema(db), SchemaError);
}

LAPILLI_TEST("開く・写す・閉じる・開き直す") {
	auto repo = fresh_repo();
	auto opened = repo.open("c1", item(), 5000);
	LAPILLI_CHECK(opened.state == CardState::open);
	LAPILLI_CHECK_EQ(opened.priority, std::string("normal"));
	LAPILLI_CHECK_EQ(*opened.remind_at, std::int64_t{5000 + kDefaultRemindAfterMs});
	LAPILLI_CHECK_EQ(opened.raised_at, std::int64_t{1000});

	//同じ出所でもう一度開いても 1 枚のまま
	auto again = repo.open("c2", item(), 6000);
	LAPILLI_CHECK_EQ(again.id, std::string("c1"));

	auto changed = item();
	changed.summary = "選び直しが要る";
	changed.owner_user_id = "u-1";
	repo.refresh("c1", changed, 7000);
	auto refreshed = repo.find("c1");
	LAPILLI_CHECK_EQ(refreshed->summary, std::string("選び直しが要る"));
	LAPILLI_CHECK_EQ(*refreshed->owner_user_id, std::string("u-1"));

	LAPILLI_CHECK(repo.close("c1", "source_resolved", 8000));
	LAPILLI_CHECK(!repo.close("c1", "source_resolved", 8001));
	auto closed = repo.find("c1");
	LAPILLI_CHECK(closed->state == CardState::closed);
	LAPILLI_CHECK_EQ(*closed->close_reason, std::string("source_resolved"));

	//閉じた出所がまた現れたら同じカードを開き直す
	auto reopened = repo.open("c3", item(), 9000);
	LAPILLI_CHECK_EQ(reopened.id, std::string("c1"));
	LAPILLI_CHECK(reopened.state == CardState::open);
	LAPILLI_CHECK(!reopened.closed_at.has_value());
	LAPILLI_CHECK_EQ(*reopened.remind_at, std::int64_t{9000 + kDefaultRemindAfterMs});
}

LAPILLI_TEST("破棄したカードは開き直さない (CC-V5-INV-08)") {
	auto db = memory_db();
	ensure_schema(db);
	db.exec(R"(INSERT INTO control_cards (id, source_kind, source_key, card_kind, summary, state, raised_at, discarded_at,
		discard_reason, created_at, updated_at) VALUES ('d1', 'hub:actio', 'task:1', 'human_judgment', 'x', 'discarded', 1, 2,
		'session_inactive', 1, 2))");
	ControlCardRepository repo(std::move(db));
	const auto card = repo.open("new", item(), 5000);
	LAPILLI_CHECK_EQ(card.id, std::string("d1"));
	LAPILLI_CHECK(card.state == CardState::discarded);
	LAPILLI_CHECK_EQ(repo.count_discarded(), std::int64_t{1});
}

LAPILLI_TEST("一覧: 既定は開いたもの、all は開閉 (破棄は discarded でだけ)") {
	auto repo = fresh_repo();
	repo.open("a", item("1"), 10);
	repo.open("b", item("2"), 10);
	repo.close("b", "source_resolved", 20);
	auto human = item("w", "human-wait");
	repo.open("c", human, 10);
	LAPILLI_CHECK_EQ(repo.list(CardState::open, 100).size(), std::size_t{2});
	LAPILLI_CHECK_EQ(repo.list(CardState::closed, 100).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(repo.list(std::nullopt, 100).size(), std::size_t{3});
	LAPILLI_CHECK_EQ(repo.list(CardState::discarded, 100).size(), std::size_t{0});
	//出所の種類の頭で絞る (TS 版の出所は混ざらない)
	const auto hub = repo.list_open_by_kind_prefix("hub:");
	LAPILLI_CHECK_EQ(hub.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(hub[0].id, std::string("a"));
	//% や _ はワイルドカードにならない
	LAPILLI_CHECK_EQ(repo.list_open_by_kind_prefix("hub%").size(), std::size_t{0});
}
