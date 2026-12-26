// Domain: persistence
// @spec Concordia の C++ 化 (新しい役割に合わせて) / 3. 突き合わせ
// 大きさや件数を、C の口や決まった形式が受ける狭い型にする (RULE_CODE_CPP §C2.6)。
#pragma once

#include <concepts>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

namespace concordia::shared {

//To に入らなければ、切り詰めずに std::out_of_range
template <std::integral To, std::integral From>
[[nodiscard]] constexpr To narrow(From value) {
	if (!std::in_range<To>(value)) throw std::out_of_range("a size does not fit the type that takes it");
	return static_cast<To>(value);
}

//小数を整数にする (小数部は切り捨てる)。入らない大きさは端に丸め、NaN は 0。範囲の外の小数をそのまま static_cast すると未定義の動作になる
[[nodiscard]] constexpr std::int64_t saturate_int64(double value) {
	constexpr double kEnd = 9223372036854775808.0;	//2^63
	if (value != value) return 0;
	if (value >= kEnd) return std::numeric_limits<std::int64_t>::max();
	if (value < -kEnd) return std::numeric_limits<std::int64_t>::min();
	return static_cast<std::int64_t>(value);
}

} // namespace concordia::shared
