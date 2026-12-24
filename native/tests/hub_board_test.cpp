// Domain: service-hub
// Hub の表: 前の値を出さない (受入条件 2)、カードを閉じる条件 (3)、owner の絞り込み (4)
#include "hub/hub_board.hpp"
#include "hub_fixture.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::hub;
using concordia::test::kObservedMs;
using concordia::test::sample_status;
using lapilli::Json;

namespace {

HubConfig config() {
	HubConfig c;
	c.services.push_back(HubServiceConfig{.code = "actio", .name = "Actio", .base_url = "http://127.0.0.1:1", .token_env = std::nullopt, .token = std::string("secret")});
	return c;
}

ReadOutcome ok_read(Json value = sample_status()) {
	return ReadOutcome{std::get<HubStatus>(validate_hub_status(value)), {}};
}

ReadOutcome down(const char* why = "timeout") {
	return ReadOutcome{std::nullopt, why};
}

struct RecordingSink final : CardSink {
	std::vector<CardEvent> events;
	void apply(const CardEvent& event) override { events.push_back(event); }
};

const Json& row(const Json& snapshot) {
	return snapshot["services"][0];
}

} // namespace

LAPILLI_TEST("まだ読んでいなければ unreachable で、値は出さない") {
	NullCardSink sink;
	const HubBoard board(config(), sink);
	const Json snap = board.snapshot(Viewer{}, kObservedMs);
	LAPILLI_CHECK_EQ(row(snap)["display"].get<std::string>(), std::string("unreachable"));
	LAPILLI_CHECK(!row(snap).contains("summary"));
	LAPILLI_CHECK(lapilli::json::stringify(snap).find("secret") == std::string::npos);
}

LAPILLI_TEST("届けば今の値を出し、届かなくなったら前の値を出さない") {
	NullCardSink sink;
	HubBoard board(config(), sink);
	board.record("actio", ok_read(), kObservedMs);
	Json snap = board.snapshot(Viewer{}, kObservedMs);
	LAPILLI_CHECK_EQ(row(snap)["display"].get<std::string>(), std::string("ok"));
	LAPILLI_CHECK_EQ(row(snap)["metrics"].size(), std::size_t{2});
	LAPILLI_CHECK_EQ(row(snap)["summary"].get<std::string>(), std::string("未着手 12 件、進行中 3 件"));

	board.record("actio", down("http 503"), kObservedMs + 60'000);
	snap = board.snapshot(Viewer{}, kObservedMs + 60'000);
	LAPILLI_CHECK_EQ(row(snap)["display"].get<std::string>(), std::string("unreachable"));
	LAPILLI_CHECK_EQ(row(snap)["reason"].get<std::string>(), std::string("http 503"));
	LAPILLI_CHECK(!row(snap).contains("summary"));
	LAPILLI_CHECK(!row(snap).contains("metrics"));
}

LAPILLI_TEST("時間が経てば同じ読み取りでも stale にして値を出さない") {
	NullCardSink sink;
	HubBoard board(config(), sink);
	board.record("actio", ok_read(), kObservedMs);
	const Json snap = board.snapshot(Viewer{}, kObservedMs + 180'001);
	LAPILLI_CHECK_EQ(row(snap)["display"].get<std::string>(), std::string("stale"));
	LAPILLI_CHECK(!row(snap).contains("metrics"));
}

LAPILLI_TEST("応答の service.code が設定と違えば型に合わないものとして扱う") {
	NullCardSink sink;
	HubBoard board(config(), sink);
	board.record("actio", ok_read(sample_status("revisor")), kObservedMs);
	LAPILLI_CHECK(board.display_state("actio", kObservedMs) == DisplayState::unreachable);
	LAPILLI_CHECK_EQ(board.open_cards().size(), std::size_t{0});
}

LAPILLI_TEST("届かない間・古い間はカードを閉じない。届いて 2 回見えなければ閉じる") {
	RecordingSink sink;
	HubBoard board(config(), sink);
	board.record("actio", ok_read(), kObservedMs);
	LAPILLI_CHECK_EQ(sink.events.size(), std::size_t{1});
	for (int i = 1; i <= 5; ++i) board.record("actio", down(), kObservedMs + i * 60'000);
	//古い応答 (observedAt が 10 分前のまま) で attention が空でも閉じない
	Json old_empty = sample_status();
	old_empty["attention"] = Json::array();
	board.record("actio", ok_read(old_empty), kObservedMs + 600'000);
	board.record("actio", ok_read(old_empty), kObservedMs + 660'000);
	LAPILLI_CHECK_EQ(board.open_cards().size(), std::size_t{1});
	//新しい応答で 2 回見えなければ閉じる
	Json fresh_empty = sample_status("actio", "2026-12-14T09:12:00.000Z");
	fresh_empty["attention"] = Json::array();
	board.record("actio", ok_read(fresh_empty), kObservedMs + 720'000);
	LAPILLI_CHECK_EQ(board.open_cards().size(), std::size_t{1});
	board.record("actio", ok_read(fresh_empty), kObservedMs + 730'000);
	LAPILLI_CHECK_EQ(board.open_cards().size(), std::size_t{0});
	LAPILLI_CHECK(sink.events.back().kind == CardEvent::Kind::close);
}

LAPILLI_TEST("owner 付きの要件は、持ち主と管理者にだけ見える") {
	NullCardSink sink;
	HubBoard board(config(), sink);
	Json value = sample_status();
	Json personal = value["attention"][0];
	personal["id"] = "run:1";
	personal["owner"] = "cr-user-owner";
	value["attention"].push_back(personal);
	board.record("actio", ok_read(value), kObservedMs);

	const auto ids = [&](const Viewer& viewer) {
		std::vector<std::string> out;
		const Json snap = board.snapshot(viewer, kObservedMs);
		for (const auto& item : row(snap)["attention"]) out.push_back(item["id"].get<std::string>());
		return out;
	};
	LAPILLI_CHECK(ids(Viewer{}) == std::vector<std::string>{"task:5075ba3e"});
	LAPILLI_CHECK(ids(Viewer{std::string("someone-else"), false}) == std::vector<std::string>{"task:5075ba3e"});
	LAPILLI_CHECK((ids(Viewer{std::string("cr-user-owner"), false}) == std::vector<std::string>{"run:1", "task:5075ba3e"}));
	LAPILLI_CHECK((ids(Viewer{std::nullopt, true}) == std::vector<std::string>{"run:1", "task:5075ba3e"}));
}
