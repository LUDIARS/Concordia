// Domain: service-hub
// Hub の attention → 管制カード (DB)。受入条件 3 (1 件増えるとカードが 1 枚、消えて 2 回読むと閉じる、届かない間は閉じない)
// と、再起動しても閉じ損ねないこと
#include "control_cards/schema.hpp"
#include "hub/hub_card_sink.hpp"
#include "hub_fixture.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::hub;
using concordia::test::kObservedMs;
using concordia::test::sample_status;
using lapilli::Json;

namespace {

control_cards::ControlCardRepository fresh_repo() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", options);
	control_cards::ensure_schema(db);
	return control_cards::ControlCardRepository(std::move(db));
}

HubConfig config(bool with_revisor = false) {
	HubConfig c;
	c.services.push_back(HubServiceConfig{.code = "actio", .name = "Actio", .base_url = "http://127.0.0.1:1", .token_env = std::nullopt, .token = std::nullopt});
	if (with_revisor) c.services.push_back(HubServiceConfig{.code = "revisor", .name = "Revisor", .base_url = "http://127.0.0.1:2", .token_env = std::nullopt, .token = std::nullopt});
	return c;
}

ReadOutcome read_at(std::int64_t observed_ms, bool with_attention) {
	Json value = sample_status("actio", shared::format_iso_ms(observed_ms));
	if (!with_attention) value["attention"] = Json::array();
	return ReadOutcome{std::get<HubStatus>(validate_hub_status(value)), {}};
}

struct Sink {
	std::int64_t now = kObservedMs;
	int next = 0;
	std::vector<std::string> logs;
	DbCardSink make(control_cards::ControlCardRepository& repo) {
		return DbCardSink(repo, [this] { return now; }, [this] { return "card-" + std::to_string(++next); },
			[this](const std::string& m) { logs.push_back(m); });
	}
};

} // namespace

LAPILLI_TEST("attention 1 件で判断カードが 1 枚でき、出所・リンク・起きた時刻を持つ") {
	auto repo = fresh_repo();
	Sink s;
	auto sink = s.make(repo);
	HubBoard board(config(), sink);
	board.record("actio", read_at(kObservedMs, true), kObservedMs);
	const auto open = repo.list_open();
	LAPILLI_CHECK_EQ(open.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(open[0].source_kind, std::string("hub:actio"));
	LAPILLI_CHECK_EQ(open[0].source_key, std::string("task:5075ba3e"));
	LAPILLI_CHECK(open[0].card_kind == control_cards::CardKind::human_judgment);
	LAPILLI_CHECK_EQ(open[0].summary, std::string("仕様の選択が要る"));
	LAPILLI_CHECK_EQ(*open[0].link, std::string("https://example.test/tasks/5075ba3e"));
	LAPILLI_CHECK_EQ(open[0].raised_at, *shared::parse_iso_ms("2026-12-14T08:12:00.000Z"));
	LAPILLI_CHECK(!open[0].owner_user_id.has_value());
}

LAPILLI_TEST("消えて 2 回読むと閉じる。届かない間は閉じない") {
	auto repo = fresh_repo();
	Sink s;
	auto sink = s.make(repo);
	HubBoard board(config(), sink);
	std::int64_t t = kObservedMs;
	board.record("actio", read_at(t, true), t);
	t += 60000;
	board.record("actio", read_at(t, false), t);
	LAPILLI_CHECK_EQ(repo.list_open().size(), std::size_t{1});
	t += 60000;
	board.record("actio", ReadOutcome{std::nullopt, "timeout"}, t);
	LAPILLI_CHECK_EQ(repo.list_open().size(), std::size_t{1});
	t += 60000;
	s.now = t;
	board.record("actio", read_at(t, false), t);
	LAPILLI_CHECK_EQ(repo.list_open().size(), std::size_t{0});
	const auto closed = repo.find("card-1");
	LAPILLI_CHECK_EQ(*closed->close_reason, std::string("source_resolved"));
	LAPILLI_CHECK_EQ(*closed->closed_at, t);

	//また現れたら同じカードを開き直す
	t += 60000;
	board.record("actio", read_at(t, true), t);
	const auto open = repo.list_open();
	LAPILLI_CHECK_EQ(open.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(open[0].id, std::string("card-1"));
}

LAPILLI_TEST("表示が変われば開いたカードに写し、owner も持つ") {
	auto repo = fresh_repo();
	Sink s;
	auto sink = s.make(repo);
	HubBoard board(config(), sink);
	board.record("actio", read_at(kObservedMs, true), kObservedMs);
	Json value = sample_status("actio", shared::format_iso_ms(kObservedMs + 60000));
	value["attention"][0]["title"] = "  選び直しが要る  ";
	value["attention"][0]["kind"] = "failure";
	value["attention"][0]["owner"] = "u-7";
	board.record("actio", ReadOutcome{std::get<HubStatus>(validate_hub_status(value)), {}}, kObservedMs + 60000);
	const auto card = repo.find("card-1");
	LAPILLI_CHECK_EQ(card->summary, std::string("選び直しが要る"));
	LAPILLI_CHECK(card->card_kind == control_cards::CardKind::human_action);
	LAPILLI_CHECK_EQ(*card->owner_user_id, std::string("u-7"));
}

LAPILLI_TEST("再起動しても DB の開いたカードを覚え直し、2 回見えなければ閉じる") {
	auto repo = fresh_repo();
	Sink s;
	{
		auto sink = s.make(repo);
		HubBoard before(config(), sink);
		before.record("actio", read_at(kObservedMs, true), kObservedMs);
	}
	auto sink = s.make(repo);
	HubBoard after(config(), sink);
	const auto restored = restore_hub_cards(after, repo, kObservedMs);
	LAPILLI_CHECK_EQ(restored.restored, std::size_t{1});
	LAPILLI_CHECK_EQ(after.open_cards().size(), std::size_t{1});
	std::int64_t t = kObservedMs + 60000;
	after.record("actio", read_at(t, false), t);
	t += 60000;
	after.record("actio", read_at(t, false), t);
	LAPILLI_CHECK_EQ(repo.list_open().size(), std::size_t{0});
}

LAPILLI_TEST("覚え直したカードがまた見えれば、開け閉めを起こさず 1 枚のまま") {
	auto repo = fresh_repo();
	Sink s;
	{
		auto sink = s.make(repo);
		HubBoard before(config(), sink);
		before.record("actio", read_at(kObservedMs, true), kObservedMs);
	}
	auto sink = s.make(repo);
	HubBoard after(config(), sink);
	restore_hub_cards(after, repo, kObservedMs);
	const auto events = after.record("actio", read_at(kObservedMs + 60000, true), kObservedMs + 60000);
	for (const auto& e : events) LAPILLI_CHECK(e.kind != CardEvent::Kind::open);
	LAPILLI_CHECK_EQ(repo.list_open().size(), std::size_t{1});
}

LAPILLI_TEST("設定から消えたサービスのカードは起動のときに閉じる (service_removed)") {
	auto repo = fresh_repo();
	Sink s;
	{
		auto sink = s.make(repo);
		HubBoard before(config(), sink);
		before.record("actio", read_at(kObservedMs, true), kObservedMs);
	}
	HubConfig other;
	other.services.push_back(HubServiceConfig{.code = "revisor", .name = "Revisor", .base_url = "http://127.0.0.1:2", .token_env = std::nullopt, .token = std::nullopt});
	auto sink = s.make(repo);
	HubBoard after(other, sink);
	const auto restored = restore_hub_cards(after, repo, kObservedMs + 1);
	LAPILLI_CHECK_EQ(restored.closed, std::size_t{1});
	LAPILLI_CHECK_EQ(*repo.find("card-1")->close_reason, std::string("service_removed"));
}

LAPILLI_TEST("TS 版の出所のカードには触れない") {
	auto repo = fresh_repo();
	control_cards::CardSourceItem wait;
	wait.source_kind = "human-wait";
	wait.source_key = "s1";
	wait.summary = "x";
	repo.open("w", wait, 1);
	Sink s;
	auto sink = s.make(repo);
	HubBoard board(config(), sink);
	LAPILLI_CHECK_EQ(restore_hub_cards(board, repo, 2).restored, std::size_t{0});
	board.record("actio", read_at(kObservedMs, false), kObservedMs);
	board.record("actio", read_at(kObservedMs + 60000, false), kObservedMs + 60000);
	LAPILLI_CHECK(repo.find("w")->state == control_cards::CardState::open);
}
