// Domain: federation
// 拠点から届くフレームの読み取り (protocol.cpp・frame_reader.hpp・chat_frames.cpp) に、でたらめな入力を流す。
// 読めたフレームは、書いてもう一度読んでも同じ文になる。
#include "federation/protocol.hpp"
#include "fuzz_target.hpp"

using namespace concordia::federation;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
	const auto parsed = parse_frame(concordia::fuzz::text_of(data, size));
	//廃止フレームは本文を読まずに捨てるので、書き戻さない
	if (!parsed.frame || std::holds_alternative<RetiredFrame>(*parsed.frame)) return 0;
	const auto text = serialize_frame(*parsed.frame);
	const auto again = parse_frame(text);
	concordia::fuzz::require(again.frame.has_value() && serialize_frame(*again.frame) == text);
	return 0;
}
