// Domain: service-hub
// 読み取り: 作り物の取得口で、届かない・型に合わない・届く を確かめる
#include "hub/hub_reader.hpp"
#include "hub_fixture.hpp"

#include <lapilli/test/check.hpp>

#include <atomic>
#include <chrono>
#include <map>
#include <thread>

using namespace concordia::hub;
using concordia::test::kObservedMs;
using concordia::test::sample_status;

namespace {

struct FakeFetcher final : StatusFetcher {
	std::map<std::string, FetchOutcome> answers;
	std::vector<std::pair<std::string, std::optional<std::string>>> calls;
	std::mutex mutex;
	FetchOutcome fetch(const std::string& url, const std::optional<std::string>& token, std::int64_t) override {
		const std::lock_guard lock(mutex);
		calls.emplace_back(url, token);
		const auto it = answers.find(url);
		return it == answers.end() ? FetchOutcome{std::nullopt, "connect"} : it->second;
	}
	std::size_t count(const std::string& url) {
		const std::lock_guard lock(mutex);
		std::size_t n = 0;
		for (const auto& call : calls) n += call.first == url ? 1 : 0;
		return n;
	}
};

HubConfig config() {
	HubConfig c;
	c.services.push_back(HubServiceConfig{.code = "actio", .name = "Actio", .base_url = "http://a.test", .token_env = std::nullopt, .token = std::string("k-actio")});
	c.services.push_back(HubServiceConfig{.code = "revisor", .name = "Revisor", .base_url = "http://r.test/", .token_env = std::nullopt, .token = std::nullopt});
	return c;
}

} // namespace

LAPILLI_TEST("取得の結果を型の検査に通す") {
	LAPILLI_CHECK(!to_read_outcome(FetchOutcome{std::nullopt, "timeout"}).status);
	LAPILLI_CHECK_EQ(to_read_outcome(FetchOutcome{std::nullopt, "timeout"}).error, std::string("timeout"));
	const auto invalid = to_read_outcome(FetchOutcome{std::string("{}"), {}});
	LAPILLI_CHECK(!invalid.status);
	LAPILLI_CHECK(invalid.error.rfind("invalid:", 0) == 0);
	LAPILLI_CHECK(to_read_outcome(FetchOutcome{lapilli::json::stringify(sample_status()), {}}).status.has_value());
}

LAPILLI_TEST("鍵を付けて <url>/v1/hub/status を読み、表に反映する") {
	FakeFetcher fetcher;
	fetcher.answers["http://a.test/v1/hub/status"] = FetchOutcome{lapilli::json::stringify(sample_status()), {}};
	NullCardSink sink;
	HubBoard board(config(), sink);
	HubReader reader(config(), fetcher, board, [] { return kObservedMs; });
	reader.poll_all();
	LAPILLI_CHECK_EQ(fetcher.calls.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(fetcher.calls[0].second.value_or(""), std::string("k-actio"));
	LAPILLI_CHECK_EQ(fetcher.calls[1].first, std::string("http://r.test/v1/hub/status"));
	LAPILLI_CHECK(!fetcher.calls[1].second.has_value());
	LAPILLI_CHECK(board.display_state("actio", kObservedMs) == DisplayState::ok);
	LAPILLI_CHECK(board.display_state("revisor", kObservedMs) == DisplayState::unreachable);
}

LAPILLI_TEST("後ろのスレッドは最初にすぐ読み、合図で読み直す") {
	FakeFetcher fetcher;
	NullCardSink sink;
	HubConfig c = config();
	c.interval_ms = 3'600'000;
	HubBoard board(c, sink);
	HubReader reader(c, fetcher, board, [] { return kObservedMs; });
	reader.start();
	const auto wait_for = [&](const std::string& url, std::size_t n) {
		for (int i = 0; i < 200 && fetcher.count(url) < n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
		return fetcher.count(url) >= n;
	};
	LAPILLI_CHECK(wait_for("http://a.test/v1/hub/status", 1));
	reader.request_refresh("actio");
	LAPILLI_CHECK(wait_for("http://a.test/v1/hub/status", 2));
	reader.stop();
	LAPILLI_CHECK_EQ(fetcher.count("http://r.test/v1/hub/status"), std::size_t{1});
}
