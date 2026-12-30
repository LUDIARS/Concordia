// Domain: http-interface
// 外の源を読む口を I/O の糸から外す作業の列
#include "http/slow_lane.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <chrono>
#include <future>

using concordia::http::SlowLane;
using concordia::http::divert;
using concordia::http::lane_handler;

LAPILLI_TEST("積んだ仕事は止めるまでに全部終わり、待ち行列が満ちれば断る") {
	std::atomic<int> done{0};
	std::promise<void> started;
	std::promise<void> gate;
	std::shared_future<void> open = gate.get_future().share();
	bool gate_opened = false;
	SlowLane lane(1, 2);
	{
		//糸が 1 本目を取ってから積む (取る前なら待ち行列に 1 本目が残る)
		LAPILLI_CHECK(lane.post([&] { started.set_value(); open.wait(); ++done; }));
		started.get_future().wait();
		const bool second = lane.post([&] { ++done; });
		const bool third = lane.post([&] { ++done; });
		const bool overflow = lane.post([&] { ++done; });
		gate.set_value();
		gate_opened = true;
		LAPILLI_CHECK(second);
		LAPILLI_CHECK(third);
		LAPILLI_CHECK(!overflow);
	}
	LAPILLI_CHECK(gate_opened);
	lane.stop();
	LAPILLI_CHECK_EQ(done.load(), 3);
	LAPILLI_CHECK(!lane.post([] {}));
}

LAPILLI_TEST("遅い口は列で、それ以外は I/O の糸で答え、溢れたら 503 busy") {
	std::promise<void> gate;
	std::shared_future<void> open = gate.get_future().share();
	SlowLane lane(1, 1);
	auto handle = [open](const lapilli::http::ServerRequest& request) {
		if (request.path == "/slow/wait") open.wait();
		return lapilli::http::ServerResponse::text(200, request.path);
	};
	lapilli::http::ServerOptions options;
	options.threads = 1;
	lapilli::http::Server server(options, lane_handler(handle, [](const lapilli::http::ServerRequest& request) { return request.path.rfind("/slow/", 0) == 0; }, lane));
	const auto port = server.listen();
	server.start();
	auto get = [port](const std::string& path) {
		lapilli::http::ClientRequest request;
		request.url = "http://127.0.0.1:" + std::to_string(port) + path;
		request.timeout = std::chrono::milliseconds(5000);
		return lapilli::http::try_fetch(request);
	};
	//1 本目が糸を塞いでいる間も、I/O の糸の口は答える
	auto blocked = std::async(std::launch::async, [&] { return get("/slow/wait"); });
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	const auto fast = get("/health");
	LAPILLI_CHECK(fast && fast->status == 200 && fast->body == "/health");
	auto queued = std::async(std::launch::async, [&] { return get("/slow/next"); });
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	const auto busy = get("/slow/overflow");
	LAPILLI_CHECK(busy && busy->status == 503);
	gate.set_value();
	const auto first = blocked.get();
	const auto second = queued.get();
	LAPILLI_CHECK(first && first->status == 200);
	LAPILLI_CHECK(second && second->status == 200 && second->body == "/slow/next");
	server.stop();
	server.wait();
	lane.stop();
}

LAPILLI_TEST("列を分ければ、一つの列が塞がっていても、ほかの列と I/O の糸は答える") {
	std::promise<void> gate;
	std::shared_future<void> open = gate.get_future().share();
	SlowLane merges(1, 1);
	SlowLane others(1, 1);
	auto handle = [open](const lapilli::http::ServerRequest& request) {
		if (request.path == "/merge") open.wait();
		return lapilli::http::ServerResponse::text(200, request.path);
	};
	const auto is = [](std::string path) { return [path = std::move(path)](const lapilli::http::ServerRequest& request) { return request.path == path; }; };
	lapilli::http::ServerOptions options;
	options.threads = 1;
	lapilli::http::Server server(options, divert(handle, is("/merge"), merges, lane_handler(handle, is("/other"), others)));
	const auto port = server.listen();
	server.start();
	auto get = [port](const std::string& path) {
		lapilli::http::ClientRequest request;
		request.url = "http://127.0.0.1:" + std::to_string(port) + path;
		request.timeout = std::chrono::milliseconds(5000);
		return lapilli::http::try_fetch(request);
	};
	auto first = std::async(std::launch::async, [&] { return get("/merge"); });
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	auto second = std::async(std::launch::async, [&] { return get("/merge"); });
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	for (const char* path : {"/merge", "/other", "/health"}) {
		const auto answer = get(path);
		LAPILLI_CHECK(answer && answer->status == (std::string_view(path) == "/merge" ? 503 : 200));
	}
	gate.set_value();
	for (auto* waiting : {&first, &second}) {
		const auto answer = waiting->get();
		LAPILLI_CHECK(answer && answer->status == 200);
	}
	server.stop();
	merges.stop();
	others.stop();
}
