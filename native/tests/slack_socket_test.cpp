// Domain: chat-platforms
// Slack: 偽の Socket Mode のサーバーと、本物の接続で 1 往復する (slack_test の続き)
#include "slack_fake_socket.hpp"

using namespace concordia::test::slack_kit;
using namespace concordia;
using namespace concordia::slack;
using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using namespace std::chrono_literals;

LAPILLI_TEST("偽の Socket Mode: hello → slash の envelope に ack で答え、disconnect で新しい URL をもらって繋ぎ直す") {
	std::mutex mutex;
	std::condition_variable cv;
	std::vector<Json> acks;
	FakeSocketMode fake([&](Ws& ws, int index) {
		write_text(ws, R"({"type":"hello","num_connections":1})");
		if (index == 1) {
			write_text(ws, R"({"envelope_id":"ev-1","type":"events_api","payload":{}})");
			write_text(ws, slash_frame("sl-1", "stat"));
			for (int i = 0; i < 2; ++i) {
				const auto ack = lapilli::json::parse(read_text(ws));
				std::lock_guard lock(mutex);
				acks.push_back(ack);
				cv.notify_all();
			}
			write_text(ws, R"({"type":"disconnect","reason":"refresh_requested"})");
			//相手が閉じるまで読む
			for (;;) read_text(ws);
		}
		write_text(ws, slash_frame("sl-2", "help"));
		const auto ack = lapilli::json::parse(read_text(ws));
		{
			std::lock_guard lock(mutex);
			acks.push_back(ack);
			cv.notify_all();
		}
		for (;;) read_text(ws);
	});

	std::vector<std::string> opened_with;
	std::vector<std::string> logs;
	RuntimeOptions options;
	options.config.api_base = "http://127.0.0.1:12980/api";
	options.config.bot_token = "xoxb-secret";
	options.config.app_token = "xapp-secret";
	options.config.channel_id = kHub;
	options.config.socket_mode = true;
	options.config.loopback = true;
	options.read_stat = [] { return stat_inputs(); };
	options.log = [&](const std::string& m) {
		std::lock_guard lock(mutex);
		logs.push_back(m);
	};
	options.socket.min_backoff = 50ms;
	options.socket.connect_timeout = 2000ms;
	options.fetch = [&](const ClientRequest& r) {
		std::lock_guard lock(mutex);
		opened_with.push_back(r.url);
		if (contains(r.url, "auth.test")) return json_response(200, lapilli::json::stringify(Json{{"ok", true}, {"team_id", kTeam}, {"user_id", "U0BOT00001"}}));
		return json_response(200, lapilli::json::stringify(Json{{"ok", true}, {"url", fake.url()}}));
	};
	Runtime runtime(std::move(options));
	runtime.start();
	{
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(cv.wait_for(lock, 5000ms, [&] { return acks.size() >= 3u; }));
	}
	runtime.stop();
	LAPILLI_CHECK(!runtime.connected());
	//止めた後にもう一度始められる (管理の口の restart、計画の決定 53)
	runtime.start();
	{
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(cv.wait_for(lock, 5000ms, [&] { return acks.size() >= 4u; }));
	}
	runtime.stop();
	std::lock_guard lock(mutex);
	LAPILLI_CHECK(acks.size() >= 3u);
	LAPILLI_CHECK_EQ(acks.at(0), (Json{{"envelope_id", "ev-1"}}));
	LAPILLI_CHECK(acks.at(1)["envelope_id"] == "sl-1");
	LAPILLI_CHECK(acks[1]["payload"]["response_type"] == "ephemeral");
	LAPILLI_CHECK(contains(acks[1]["payload"]["text"].get<std::string>(), "開いている管制カード: 3 件"));
	LAPILLI_CHECK(acks.at(2)["envelope_id"] == "sl-2");
	LAPILLI_CHECK(contains(acks[2]["payload"]["text"].get<std::string>(), "/concordia help"));
	LAPILLI_CHECK(fake.connections.load() >= 2);
	std::size_t opens = 0;
	for (const auto& url : opened_with) opens += contains(url, "apps.connections.open") ? 1 : 0;
	LAPILLI_CHECK(opens >= 2u);
	for (const auto& m : logs) {
		LAPILLI_CHECK(!contains(m, "secret"));
		LAPILLI_CHECK(!contains(m, "ticket"));
	}
}
