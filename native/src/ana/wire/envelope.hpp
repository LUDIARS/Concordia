// Domain: ana-engine
// 応答の外側 {data, chainState, trace} と、エラーの diagnostics の読み書き (共通 IF 案 §6.1・§9)。
#pragma once
#include "ana/services/provider.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::ana::wire {

//CBOR の map 一つでなければ失敗。max_bytes はフレームの上限
Checked<Json> decode_map(std::string_view bytes, std::size_t max_bytes);

Checked<std::string> encode_reply(const Replied<Json>& reply);
Checked<Replied<Json>> decode_reply(std::string_view bytes, std::size_t max_bytes);

//trace が無ければ空の配列、あれば {chainState, trace} を一つ
Checked<std::string> encode_diagnostics(const std::vector<TraceCall>& trace);
Checked<std::vector<TraceCall>> decode_diagnostics(std::string_view bytes, std::size_t max_bytes);

} // namespace concordia::ana::wire
