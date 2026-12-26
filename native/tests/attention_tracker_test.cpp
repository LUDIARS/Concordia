// Domain: service-hub
// attention → 管制カード (受入条件 3)
#include "hub/attention_tracker.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::hub;

namespace {

Attention item(const std::string& id, const std::string& title = "t") {
	Attention a;
	a.id = id;
	a.kind = AttentionKind::human_action;
	a.title = title;
	a.since = "2026-12-14T08:00:00.000Z";
	a.since_ms = 1797235200000;
	return a;
}

} // namespace

LAPILLI_TEST("要件が 1 件増えるとカードが 1 枚開く。出所は hub:<code>") {
	AttentionTracker tracker;
	const auto events = tracker.observe("actio", {item("a")});
	LAPILLI_CHECK_EQ(events.size(), std::size_t{1});
	LAPILLI_CHECK(events[0].kind == CardEvent::Kind::open);
	LAPILLI_CHECK_EQ(events[0].source_kind(), std::string("hub:actio"));
	LAPILLI_CHECK_EQ(tracker.observe("actio", {item("a")}).size(), std::size_t{0});
	LAPILLI_CHECK_EQ(tracker.open_cards().size(), std::size_t{1});
}

LAPILLI_TEST("続けて 2 回見えなかったら閉じる。1 回で戻れば閉じない") {
	AttentionTracker tracker;
	tracker.observe("actio", {item("a")});
	LAPILLI_CHECK_EQ(tracker.observe("actio", {}).size(), std::size_t{0});
	tracker.observe("actio", {item("a")});
	LAPILLI_CHECK_EQ(tracker.observe("actio", {}).size(), std::size_t{0});
	const auto events = tracker.observe("actio", {});
	LAPILLI_CHECK_EQ(events.size(), std::size_t{1});
	LAPILLI_CHECK(events[0].kind == CardEvent::Kind::close);
	LAPILLI_CHECK_EQ(tracker.open_cards().size(), std::size_t{0});
}

LAPILLI_TEST("同じ id でもサービスが違えば別のカード。他のサービスの読み取りでは閉じない") {
	AttentionTracker tracker;
	tracker.observe("actio", {item("x")});
	tracker.observe("revisor", {item("x")});
	LAPILLI_CHECK_EQ(tracker.open_cards().size(), std::size_t{2});
	tracker.observe("revisor", {});
	tracker.observe("revisor", {});
	LAPILLI_CHECK_EQ(tracker.open_cards("actio").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(tracker.open_cards("revisor").size(), std::size_t{0});
}

LAPILLI_TEST("中身が変わったら update を出す") {
	AttentionTracker tracker;
	tracker.observe("actio", {item("a", "old")});
	const auto events = tracker.observe("actio", {item("a", "new")});
	LAPILLI_CHECK_EQ(events.size(), std::size_t{1});
	LAPILLI_CHECK(events[0].kind == CardEvent::Kind::update);
	LAPILLI_CHECK_EQ(tracker.open_cards()[0].attention.title, std::string("new"));
}

LAPILLI_TEST("設定から消えたサービスのカードは閉じる") {
	AttentionTracker tracker;
	tracker.observe("actio", {item("a"), item("b")});
	LAPILLI_CHECK_EQ(tracker.forget_service("actio").size(), std::size_t{2});
	LAPILLI_CHECK_EQ(tracker.open_cards().size(), std::size_t{0});
}
