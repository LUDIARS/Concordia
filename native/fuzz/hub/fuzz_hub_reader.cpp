// Domain: service-hub
// 各サービスの hub-status の応答の読み取り (hub_reader.cpp・hub_status.cpp) に、でたらめな入力を流す。
#include "fuzz_target.hpp"
#include "hub/hub_reader.hpp"

using namespace concordia::hub;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
	const auto outcome = to_read_outcome(FetchOutcome{.body = std::string(concordia::fuzz::text_of(data, size)), .error = {}});
	//読めないときは必ず理由がある
	concordia::fuzz::require(outcome.status.has_value() == outcome.error.empty());
	return 0;
}
