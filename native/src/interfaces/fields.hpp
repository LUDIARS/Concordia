// Domain: http-interface
// 道具と操作の入力の欄。検査の型 (zod の写し) と、見せる JSON Schema を一緒に持つ。MCP の道具と CLI の命令が同じ物を使う。
// Thread-safety: 値だけ。作った後は変えない。
#pragma once
#include "http/zod_schema.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace concordia::interfaces {

using lapilli::json::Json;

struct Field {
	std::string name;
	http::zod::Type type;
	Json schema;
	bool required = true;
};

Field optional(Field field);
//null も受ける (空にして消す欄)
Field nullable(Field field);
Field described(Field field, const char* description);
//max が 0 なら上限なし
Field text(const char* name, std::size_t min, std::size_t max);
Field choice(const char* name, const std::vector<std::string>& values);
Field integer(const char* name, std::int64_t min, std::int64_t max);
Field flag(const char* name);
//文字列の並び (件数と 1 つの長さの上限)
Field texts(const char* name, std::size_t min_items, std::size_t max_items, std::size_t max_length);
//中を口の側で検査する JSON の値 (object か array)
Field json_value(const char* name);

//MCP の inputSchema。SDK の zod-to-json-schema と同じ形
Json input_schema(const std::vector<Field>& fields);

//通れば値、誤りなら nullopt にして文を error に置く。arguments の nullptr は「無い」
std::optional<Json> checked_input(const std::vector<Field>& fields, const Json* arguments, std::string& error);

} // namespace concordia::interfaces
