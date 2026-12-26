// Domain: persistence
// 表示用の文字列の整え方と ID。
#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace concordia::shared {

//TS 版 clipText と同じ: 空白 (JS の \s) の並びを 1 つの空白にし、前後を落とし、
//コードポイントで max を超えたら max - 1 個に詰めて「…」を付ける。入力は正しい UTF-8 とする
std::string clip_text(std::string_view text, std::size_t max);

//ランダムな UUID v4 (小文字、TS 版の randomUUID と同じ形)
std::string random_uuid();

} // namespace concordia::shared
