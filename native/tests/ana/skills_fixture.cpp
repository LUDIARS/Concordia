// Test-only transcript: receive one synthetic event, negotiate fixed provider operations,
// return the SFPC projection. No networking or live credential resolution.
#include "ana/skills_bench.hpp"

#include <iostream>

namespace {
using namespace concordia::ana;

Json receive() {
	std::string line;
	if (!std::getline(std::cin, line) || line.size() > 4096) throw std::runtime_error("missing fixture");
	return lapilli::json::parse(line);
}

Json exchange(const Json& operation) {
	std::cout << operation.dump() << std::endl;
	return receive();
}
} // namespace

// NOLINTNEXTLINE(cpp-rules-C3.2): テストが起動する相手役のプログラムで、テストの部品は使わない (§C3)
int main(int argc, char** argv) {
	if (argc != 2) return 2;
	try {
		const auto input = receive();
		test::SkillsBench b("receipt-total", input.at("sample"), argv[1]);
		b.exchange = exchange;
		if (input.at("operation") == "execute") {
			const auto started = b.start();
			if (!started.existing) {
				b.drive();
				if (b.money.preview) {
					auto answer = exchange({{"method", "approve"}, {"event", b.caller.chain}, {"preview", *b.money.preview}});
					const bool matches = answer == b.summary;
					b.summary = std::move(answer);
					b.decide(matches ? DecisionChoice::allow : DecisionChoice::deny);
				}
			}
		} else if (input.at("operation") == "read") {
			b.clock += 2000; // deterministic time advance for the next scheduled observation
		} else return 2;
		b.drive();
		std::cout << Json{{"envelope", b.read()}}.dump() << std::endl;
		return 0;
	} catch (const std::exception&) {
		std::cerr << "invalid or unavailable fixture" << std::endl;
		return 1;
	}
}
