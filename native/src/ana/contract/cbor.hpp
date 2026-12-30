// Domain: ana-engine
// 決定的 CBOR (共通 IF 案 §3.2・§5.1)。ダイジェスト (declRev・inputHash) と新しいサービス間通信の本文に使う。
//   許すもの: 整数 (|n| ≤ 2^53-1)・UTF-8 の文字列・配列・文字列キーの map・真偽値
//   許さないもの: 浮動小数・byte string・tag・null・undefined・不定長・最短でない整数と長さ・重複キー・末尾の余り
//   map のキーは符号化したキーのバイト辞書順 (RFC 8949 §4.2.1)
#pragma once
#include "ana/contract/primitives.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace concordia::ana::cbor {

struct Limits {
	std::size_t max_bytes = 1u << 20;
	std::size_t max_items = 65536;	//値とキーの合計
	std::size_t max_depth = 16;
};

//許さない値を含めば失敗 (path は JSON の場所)
Checked<std::string> encode(const Json& value);

//厳格な復号。キーの並び順が決定的でないものは require_canonical のときだけ拒む (通信の本文は順を問わず、ダイジェストの照合では求める)
Checked<Json> decode(std::string_view bytes, const Limits& limits = {}, bool require_canonical = false);

//決定的 CBOR の SHA-256 (小文字 hex)
Checked<std::string> digest(const Json& value);

} // namespace concordia::ana::cbor
