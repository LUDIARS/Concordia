// Domain: service-chain
#include "chain/genius_link.hpp"

#include "chain/json_bridge.hpp"

#include <chrono>
#include <string>
#include <utility>

namespace concordia::chain {

using lapilli::Json;

namespace {

constexpr std::uint16_t kCardSearch = 0x0701;
constexpr double kMillion = 1'000'000;

std::string reason_of(const celeritas::Answer& answer) {
	if (!answer.refused) return "Genius につながらないか、時間内に答えない";
	switch (answer.refused->code) {
	case kGeniusPeer.unauthenticated:
	case 0x0703: return "Genius が Concordia からの要求を認めない";
	case 0x0705: return "Genius が混んでいる";
	case 0x0707: return "Genius の埋め込みの模型が答えない";
	default: return "Genius が検索を拒否した (error " + std::to_string(answer.refused->code) + ")";
	}
}

} // namespace

ana::CardSearch card_search(SingleCaller caller) {
	return [caller = std::move(caller)](const Json& query, std::int64_t budget_ms) -> std::expected<Json, std::string> {
		const auto answer = caller.call(kCardSearch, query, std::chrono::milliseconds(budget_ms));
		if (!answer.body) return std::unexpected(reason_of(answer));
		auto body = from_portus(*answer.body);
		const auto cards = body.find("cards");
		if (cards == body.end() || !cards->is_array()) return body;
		for (auto& card : *cards) {
			if (!card.is_object()) continue;
			const auto points = card.find("scorePpm");
			if (points != card.end() && points->is_number()) card["score"] = points->get<double>() / kMillion;
		}
		return body;
	};
}

} // namespace concordia::chain
