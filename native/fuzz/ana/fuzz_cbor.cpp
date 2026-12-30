// Domain: ana-engine
// 決定的 CBOR の復号 (cbor.cpp) に、でたらめな入力を流す。
// 読めた値は符号化し直せて、決定的な並びの入力なら元のバイト列に戻る。
#include "ana/contract/cbor.hpp"
#include "fuzz_target.hpp"

using namespace concordia::ana;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
	const auto bytes = concordia::fuzz::text_of(data, size);
	const auto value = cbor::decode(bytes);
	if (!value) return 0;
	const auto encoded = cbor::encode(*value);
	concordia::fuzz::require(encoded.has_value());
	const auto again = cbor::decode(*encoded, {}, true);
	//map の順は決定的な並びに変わるので、値ではなく符号化した物を比べる
	concordia::fuzz::require(again && cbor::encode(*again) == *encoded);
	if (cbor::decode(bytes, {}, true)) concordia::fuzz::require(*encoded == bytes);
	return 0;
}
