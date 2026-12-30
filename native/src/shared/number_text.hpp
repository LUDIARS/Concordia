// Domain: persistence
// 文字列から数へ。全文字を読めたときだけ値を返す (RULE_CODE_CPP §C2.2)。
// std::stoi などは前の空白を飛ばし、数字の後ろに残った文字を見ない。整数の 2 つはどちらもしない。
#pragma once

#include <lapilli/js_math.hpp>
#include <lapilli/text.hpp>

#include <charconv>
#include <cmath>
#include <concepts>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace concordia::shared {

//base 進の整数 (符号付きの型なら先頭の '-' も)。ほかの文字がある・型に入らないときは nullopt
template <std::integral T>
[[nodiscard]] std::optional<T> parse_integer(std::string_view text, int base = 10) {
	T value{};
	const char* const end = text.data() + text.size();
	const auto parsed = std::from_chars(text.data(), end, value, base);
	if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
	return value;
}

//形を先に確かめた所で使う。それでも整数でなければ std::out_of_range
template <std::integral T>
[[nodiscard]] T require_integer(std::string_view text, int base = 10) {
	if (const auto value = parse_integer<T>(text, base)) return *value;
	throw std::out_of_range("not an integer within its range");
}

//小数を含む数。JS の Number(text) の読み方 (前後の空白は除く。ロケールによらない)。空・数でない・無限大は nullopt
[[nodiscard]] inline std::optional<double> parse_number(std::string_view text) {
	if (lapilli::text::js_trim(text).empty()) return std::nullopt;
	const double value = lapilli::js_math::js_to_number(text);
	if (!std::isfinite(value)) return std::nullopt;
	return value;
}

} // namespace concordia::shared
