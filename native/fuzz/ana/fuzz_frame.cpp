// Domain: ana-engine
// サービス間 transport のフレームの復号 (frame.cpp) に、でたらめな入力を流す。
// 読めた物は、符号化し直すと元と同じバイト列になる。
#include "ana/wire/frame.hpp"
#include "fuzz_target.hpp"

using namespace concordia::ana::wire;
using concordia::fuzz::require;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
	constexpr std::uint32_t kMaxLength = 4096;
	const auto bytes = concordia::fuzz::text_of(data, size);
	FrameReader reader(kMaxLength);
	//2 つに分けて渡しても同じに読める
	reader.push(bytes.substr(0, size / 2));
	std::string written;
	for (int part = 0; part < 2; ++part) {
		for (;;) {
			const auto next = reader.next();
			if (!next) return 0;	//壊れたフレーム。接続を切る所なので先は読まない
			if (!*next) break;
			const Frame& frame = **next;
			const auto encoded = encode_frame(frame, kMaxLength);
			require(encoded.has_value());
			written += *encoded;
			if (const auto request = decode_request(frame.body)) require(encode_request(*request) == frame.body);
			if (const auto error = decode_error(frame.body)) {
				//予約の bit は読み捨てるので、書き戻した物がもう一度同じに読めることだけを見る
				const auto body = encode_error(*error);
				require(body && decode_error(*body) == *error);
			}
		}
		require(bytes.starts_with(written));
		if (part == 0) reader.push(bytes.substr(size / 2));
	}
	return 0;
}
