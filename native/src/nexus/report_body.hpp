// Domain: nexus-intake
// Nexus が送る JSON の本文を読む部品 (観測・カード・使用量で共通)。形が違えば、場所を付けた英語の 1 行を Invalid で投げる。
// 値は理由に入れない (知らない鍵の名前だけを入れる)。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::nexus {

template <class T>
struct Parsed {
	std::optional<T> value;
	std::string error;	//value が無いときの理由 (英語の 1 行)
};

namespace body {

using lapilli::json::Json;

struct Invalid {
	std::string message;
};

[[noreturn]] void fail(const std::string& message);
Json parse(std::string_view text, std::size_t max_bytes);
//object で、挙げた鍵だけを持つ
void strict(const Json& object, const std::string& path, std::initializer_list<std::string_view> keys);
//schemaVersion が 1
void schema_version(const Json& object, const std::string& path);
//文字列 (UTF-8 のバイト数で min..max、制御文字なし)
std::string text(const Json& object, const std::string& path, const char* key, std::size_t min, std::size_t max);
std::optional<std::string> optional_text(const Json& object, const std::string& path, const char* key, std::size_t min, std::size_t max);
//英数字と . _ : / @ [ ] - だけの名前 (文章を入れられない)
std::string token(const Json& object, const std::string& path, const char* key, std::size_t max);
std::optional<std::string> optional_token(const Json& object, const std::string& path, const char* key, std::size_t max);
std::string one_of(const Json& object, const std::string& path, const char* key, std::initializer_list<std::string_view> values);
std::string iso_time(const Json& object, const std::string& path, const char* key, std::int64_t* ms = nullptr);
bool boolean(const Json& object, const std::string& path, const char* key);
//0..max の整数
std::int64_t count(const Json& object, const std::string& path, const char* key, std::int64_t max);
std::optional<std::int64_t> optional_count(const Json& object, const std::string& path, const char* key, std::int64_t max);
const Json& array(const Json& object, const std::string& path, const char* key, std::size_t max);

} // namespace body
} // namespace concordia::nexus
