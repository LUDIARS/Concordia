// Domain: persistence
// 大きさや件数を、C の口や決まった形式が受ける狭い型にする (RULE_CODE_CPP §C2.6)。
#pragma once

#include <concepts>
#include <stdexcept>
#include <utility>

namespace concordia::shared {

//To に入らなければ、切り詰めずに std::out_of_range
template <std::integral To, std::integral From>
[[nodiscard]] constexpr To narrow(From value) {
	if (!std::in_range<To>(value)) throw std::out_of_range("a size does not fit the type that takes it");
	return static_cast<To>(value);
}

} // namespace concordia::shared
