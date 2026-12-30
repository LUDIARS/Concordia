// Domain: execution-worker
// 同じ PC の中の口: 本物の Unix ソケットか名前付きパイプで、同時の頼み・大きい行・黙った相手・止め方・二重の起動を確かめる。
#include "worker/door.hpp"

#include <lapilli/test/check.hpp>

#include <atomic>
#include <filesystem>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace concordia::worker;
using namespace std::chrono_literals;

namespace {

std::string new_endpoint() {
	const auto name = "concordia-door-" + std::to_string(std::random_device{}());
#ifdef _WIN32
	return R"(\\.\pipe\)" + name;
#else
	return (std::filesystem::temp_directory_path() / name).string();
#endif
}

struct World {
	std::string endpoint = new_endpoint();
	std::unique_ptr<Listener> listener = listen(endpoint);
	std::atomic<int> answered = 0;
	std::jthread server{[this] {
		serve(*listener, 3, [this](const std::string& line) {
			++answered;
			return "<" + line + ">";
		});
	}};
	~World() { listener->stop(); }
	std::optional<std::string> ask(const std::string& line) const {
		const auto stream = connect(endpoint);
		if (!stream || !stream->write_all(line + "\n", 5s)) return std::nullopt;
		return read_line(*stream, 4 << 20, 10s);
	}
};

} // namespace

LAPILLI_TEST("同時の頼みにそれぞれの答えを返し、大きい行も欠けない") {
	const World world;
	LAPILLI_CHECK_EQ(world.ask("a").value_or(""), std::string("<a>"));
	std::atomic<int> good = 0;
	{
		std::vector<std::jthread> askers;
		for (int i = 0; i < 12; ++i) {
			askers.emplace_back([&, i] {
				const std::string line(static_cast<std::size_t>(i) * 40'000 + 1, static_cast<char>('a' + i));
				if (world.ask(line) == "<" + line + ">") ++good;
			});
		}
	}
	LAPILLI_CHECK_EQ(good.load(), 12);
}

LAPILLI_TEST("黙った相手と、答えを読まずに去った相手がいても、ほかの頼みに答える") {
	const World world;
	const auto silent = connect(world.endpoint);
	LAPILLI_CHECK(silent != nullptr);
	{
		const auto rude = connect(world.endpoint);
		LAPILLI_CHECK(rude && rude->write_all("x\n", 5s));
	}
	LAPILLI_CHECK_EQ(world.ask("b").value_or(""), std::string("<b>"));
}

LAPILLI_TEST("2 つ目のワーカーは同じ口を開けない。止めれば、口は消えて、また開ける") {
	const auto endpoint = new_endpoint();
	{
		const auto first = listen(endpoint);
		bool refused = false;
		try {
			(void)listen(endpoint);
		} catch (const DoorError&) {
			refused = true;
		}
		LAPILLI_CHECK(refused);
#ifndef _WIN32
		LAPILLI_CHECK((std::filesystem::status(endpoint).permissions() & std::filesystem::perms(0777)) == std::filesystem::perms(0600));
#endif
	}
	LAPILLI_CHECK(connect(endpoint) == nullptr);
	(void)listen(endpoint);
#ifndef _WIN32
	std::filesystem::remove(endpoint + ".lock");
#endif
}

LAPILLI_TEST("場所は、決まった形だけ") {
#ifdef _WIN32
	LAPILLI_CHECK(endpoint_problem(R"(\\.\pipe\concordia-worker)").empty());
	for (const char* bad : {"", R"(\\.\pipe\)", R"(\\server\pipe\x)", R"(\\.\pipe\a\b)", "C:/x"}) LAPILLI_CHECK(!endpoint_problem(bad).empty());
#else
	LAPILLI_CHECK(endpoint_problem("/run/concordia/worker.sock").empty());
	for (const std::string& bad : {std::string(), std::string("worker.sock"), std::string("/run/"), "/" + std::string(200, 'x')}) LAPILLI_CHECK(!endpoint_problem(bad).empty());
#endif
}
