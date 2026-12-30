// Domain: org-key-budget
// @spec 組織キー予算 — 組織名義の API キーの使用量を人ごとに配分する / 5. 予算の単位と持ち主 / 5.4 期間・通貨・単価・初期値
#include "ai/price.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <regex>

namespace concordia::ai {
namespace {

constexpr double kCacheRead = 0.1;
constexpr double kCacheWrite5m = 1.25;
constexpr double kCacheWrite1h = 2.0;
constexpr double kWebSearchUsd = 10.0 / 1000;

struct Row {
	const char* pattern;
	double input;
	double output;
};
//上から順に最初に当たった行を使う。TS 版の表と同じ順・同じ値
constexpr std::array<Row, 12> kTable = {{
	{"fable-5|mythos-5|mythos-preview", 10, 50},
	{"opus-5-5", 4, 20},
	{"opus-5", 5, 25},
	{"opus-4-(5|6|7|8)", 5, 25},
	{"opus-4-(0|1)|opus-4\\b|claude-3-opus|opus-3", 15, 75},
	{"sonnet-5", 3, 15},
	{"sonnet-4", 3, 15},
	{"sonnet-3-7|3-7-sonnet|claude-3-5-sonnet|sonnet-3-5", 3, 15},
	{"haiku-5", 0.5, 2.5},
	{"haiku-4", 1, 5},
	{"haiku-3-5|3-5-haiku", 0.8, 4},
	{"claude-3-haiku|haiku-3", 0.25, 1.25},
}};

const std::array<std::regex, kTable.size()>& patterns() {
	static const auto kPatterns = [] {
		std::array<std::regex, kTable.size()> out;
		for (std::size_t i = 0; i < kTable.size(); ++i) out[i] = std::regex(kTable[i].pattern, std::regex::ECMAScript);
		return out;
	}();
	return kPatterns;
}

} // namespace

std::optional<Price> org_key_price(std::string_view vendor, std::string_view model) {
	if (vendor != "anthropic" || model.empty()) return std::nullopt;
	const auto name = lapilli::text::ascii_lower(model);
	for (std::size_t i = 0; i < kTable.size(); ++i) {
		if (!std::regex_search(name, patterns()[i])) continue;
		const auto& row = kTable[i];
		return Price{row.input, row.output, row.input * kCacheRead, row.input * kCacheWrite5m, row.input * kCacheWrite1h, kWebSearchUsd};
	}
	return std::nullopt;
}

const std::string& price_table_version() {
	static const std::string kVersion = [] {
		using lapilli::json::Json;
		Json rows = Json::array();
		for (const auto& row : kTable) rows.push_back(Json::array({row.pattern, row.input, row.output}));
		const Json canonical{{"anthropic", std::move(rows)}, {"openai", Json::array()}, {"multipliers", Json::array({kCacheRead, kCacheWrite5m, kCacheWrite1h})},
			{"anthropicWebSearchUsdPerCall", kWebSearchUsd}};
		return lapilli::crypto::sha256_hex(lapilli::json::stringify(canonical)).substr(0, 16);
	}();
	return kVersion;
}

std::int64_t text_tokens_upper_bound(std::string_view utf8) {
	std::int64_t ascii = 0;
	std::int64_t other = 0;
	for (const char ch : utf8) {
		const auto byte = static_cast<unsigned char>(ch);
		if (byte < 0x80) ++ascii;
		else if ((byte & 0xC0) != 0x80) ++other;	//続きのバイトは数えない
	}
	return ((ascii + 3) / 4 + other) * 2;
}

std::optional<Amount> estimate_call(const std::optional<Price>& price, const CallEstimate& call) {
	if (!price) return std::nullopt;
	if (std::min({call.input_tokens, call.max_output_tokens, call.web_search_uses, call.web_fetch_uses, call.web_fetch_max_tokens}) < 0) return std::nullopt;
	if (call.web_search_uses > 0 && !price->web_search) return std::nullopt;
	//道具を回すたびに、足された結果と出力を含めた全部を読み直すとして数える
	const auto rereads = call.web_search_uses + call.web_fetch_uses;
	const auto appended = call.web_search_uses * kWebSearchResultTokens + call.web_fetch_uses * call.web_fetch_max_tokens + call.max_output_tokens;
	const auto billed = call.input_tokens + rereads * (call.input_tokens + appended);
	const double rate = std::max({price->input, price->cache_write_5m, price->cache_write_1h, price->cache_read});
	const double micro = static_cast<double>(billed) * rate + static_cast<double>(call.max_output_tokens) * price->output +
		static_cast<double>(call.web_search_uses) * price->web_search.value_or(0) * kMicroUsdPerUsd;
	return Amount{static_cast<std::int64_t>(std::ceil(micro)), call.counts_turn ? 1 : 0};
}

std::optional<std::int64_t> actual_cost(const std::optional<Price>& price, const Usage& usage) {
	if (!price) return std::nullopt;
	if (std::min({usage.input, usage.cache_read, usage.cache_write_5m, usage.cache_write_1h, usage.output, usage.web_search, usage.web_fetch}) < 0) return std::nullopt;
	if (usage.web_search > 0 && !price->web_search) return std::nullopt;
	const double micro = static_cast<double>(usage.input) * price->input + static_cast<double>(usage.cache_read) * price->cache_read +
		static_cast<double>(usage.cache_write_5m) * price->cache_write_5m + static_cast<double>(usage.cache_write_1h) * price->cache_write_1h +
		static_cast<double>(usage.output) * price->output + static_cast<double>(usage.web_search) * price->web_search.value_or(0) * kMicroUsdPerUsd;
	return static_cast<std::int64_t>(std::ceil(micro));
}

} // namespace concordia::ai
