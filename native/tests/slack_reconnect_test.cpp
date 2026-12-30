// Domain: chat-platforms
// Slack: 本物の接続での、閉じ方・止まり方・繋ぎ直し (slack_test の続き)
#include "slack_fake_socket.hpp"

using namespace concordia::test::slack_kit;
using namespace concordia;
using namespace concordia::slack;
using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using namespace std::chrono_literals;

LAPILLI_TEST("接続の 1 本: 送っている最中に閉じても、送り中の文を壊さず、残りは送らない") {
	std::mutex mutex;
	std::vector<std::string> received;
	{
		FakeSocketMode fake([&](Ws& ws, int) {
			for (;;) {
				auto text = read_text(ws);
				std::lock_guard lock(mutex);
				received.push_back(std::move(text));
			}
		});
		const auto port = std::to_string(fake.acceptor.local_endpoint().port());
		for (int round = 0; round < 20; ++round) {
			net::io_context ioc;
			boost::asio::ssl::context tls{boost::asio::ssl::context::tls_client};
			std::shared_ptr<notify::ws::Link> link;
			notify::ws::LinkEvents events;
			events.opened = [&link](bool ok, const std::string&) {
				if (!ok) return;
				link->send(std::string(500, 'a'));
				link->send("never");
				link->close();
			};
			events.text = [](std::string) {};
			events.closed = [](int) {};
			link = notify::ws::open_link(ioc, tls, {"127.0.0.1", port, "127.0.0.1:" + port, "/", false}, std::move(events), {}, 2000ms);
			ioc.run_for(5s);
		}
	}
	for (const auto& text : received) LAPILLI_CHECK_EQ(text, std::string(500, 'a'));
}

LAPILLI_TEST("偽の Socket Mode: link_disabled では繋ぎ直さない") {
	FakeSocketMode fake([&](Ws& ws, int) {
		write_text(ws, R"({"type":"hello"})");
		write_text(ws, R"({"type":"disconnect","reason":"link_disabled"})");
		for (;;) read_text(ws);
	});
	std::mutex mutex;
	std::condition_variable cv;
	std::vector<std::string> warnings;
	SlackSocketOptions options;
	options.open_url = [&fake](std::string*) { return std::optional<std::string>(fake.url()); };
	options.min_backoff = 50ms;
	options.warn = [&](const std::string& w) {
		std::lock_guard lock(mutex);
		warnings.push_back(w);
		cv.notify_all();
	};
	SlackSocket socket(options);
	socket.start();
	{
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(cv.wait_for(lock, 5000ms, [&] {
			for (const auto& w : warnings)
				if (contains(w, "link_disabled")) return true;
			return false;
		}));
	}
	std::this_thread::sleep_for(300ms);
	socket.stop();
	LAPILLI_CHECK_EQ(fake.connections.load(), 1);
	LAPILLI_CHECK(!socket.connected());
}

LAPILLI_TEST("偽の Socket Mode: hello が来なければ繋ぎ直す") {
	FakeSocketMode fake([&](Ws& ws, int) {
		for (;;) read_text(ws);
	});
	SlackSocketOptions options;
	options.open_url = [&fake](std::string*) { return std::optional<std::string>(fake.url()); };
	options.min_backoff = 50ms;
	options.hello_timeout = 200ms;
	SlackSocket socket(options);
	socket.start();
	for (int i = 0; i < 100 && fake.connections.load() < 2; ++i) std::this_thread::sleep_for(20ms);
	socket.stop();
	LAPILLI_CHECK(fake.connections.load() >= 2);
}
