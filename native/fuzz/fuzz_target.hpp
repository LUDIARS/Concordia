// Domain: tooling
// fuzz の入口の共通の道具 (RULE_CODE_CPP §C3.8)。
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

//libFuzzer と corpus_main.cpp が呼ぶ入口
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace concordia::fuzz {

inline std::string_view text_of(const std::uint8_t* data, std::size_t size) {
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): libFuzzer の口はバイトを uint8_t* で渡す (§C2.5)
	return {reinterpret_cast<const char*>(data), size};
}

//満たさなければ落ちる (libFuzzer はそのときの入力を残す)
inline void require(bool condition) {
	if (!condition) std::abort();
}

} // namespace concordia::fuzz
