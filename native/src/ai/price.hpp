// Domain: org-key-budget
// 組織の API キーで呼ぶモデルの単価と、費用の見積もり・精算 (計画の決定 71。TS 版 src/cost/price-table.ts・src/org-budget/budget-{estimate,settlement}.ts の写し)。
//   - 費用は整数の micro-USD (1 USD = 1,000,000)。1 トークンの USD / 100 万トークンの単価は、そのまま 1 トークンの micro-USD になる。
//   - 単価の無いモデルは nullopt。費用を確かめられないので呼ばない。
//   - 見積もりは最大で取る: 文は推定の 2 倍、出力は max_tokens を全部、道具は回数を全部使ったとして数える。
// Thread-safety: 純関数だけ。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::ai {

inline constexpr double kMicroUsdPerUsd = 1'000'000;

struct Price {
	double input = 0;	//USD / 100 万トークン
	double output = 0;
	double cache_read = 0;
	double cache_write_5m = 0;
	double cache_write_1h = 0;
	std::optional<double> web_search;	//USD / 1 回
	bool operator==(const Price&) const = default;
};

//vendor は anthropic だけ単価を持つ
std::optional<Price> org_key_price(std::string_view vendor, std::string_view model);
//単価表の版。台帳の行に残し、どの単価で数えたかを後から確かめられるようにする
const std::string& price_table_version();

struct Amount {
	std::int64_t micro_usd = 0;
	std::int64_t turns = 0;
	bool operator==(const Amount&) const = default;
};

std::int64_t text_tokens_upper_bound(std::string_view utf8);
inline constexpr std::int64_t kImageTokens = 10'000;
inline constexpr std::int64_t kWebSearchResultTokens = 10'000;

struct CallEstimate {
	std::int64_t input_tokens = 0;
	std::int64_t max_output_tokens = 0;
	std::int64_t web_search_uses = 0;
	std::int64_t web_fetch_uses = 0;
	std::int64_t web_fetch_max_tokens = 0;	//1 回の取得の本文の上限
	bool counts_turn = true;	//ひと続きの呼び出しの初めだけ回数を数える
};
//1 回の呼び出しの最大の費用
std::optional<Amount> estimate_call(const std::optional<Price>& price, const CallEstimate& call);

//応答の usage
struct Usage {
	std::int64_t input = 0;
	std::int64_t cache_read = 0;
	std::int64_t cache_write_5m = 0;
	std::int64_t cache_write_1h = 0;
	std::int64_t output = 0;
	std::int64_t web_search = 0;
	std::int64_t web_fetch = 0;
	bool operator==(const Usage&) const = default;
};
//実額 (切り上げ)。単価が無い・値が壊れているときは nullopt
std::optional<std::int64_t> actual_cost(const std::optional<Price>& price, const Usage& usage);

} // namespace concordia::ai
