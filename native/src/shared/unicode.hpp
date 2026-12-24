// Domain: persistence
// JS と同じ Unicode の正規化と小文字化 (計画の決定 61)。表は自動生成 (native/tools/unicode_tables.mjs)。入力は正しい UTF-8 とする。
#pragma once
#include <string>
#include <string_view>

namespace concordia::shared {

//String#normalize("NFKC")
std::string nfkc(std::string_view text);
//String#toLowerCase。語末のシグマだけは、前後が「大小のある字」かの近似で決める
std::string unicode_lower(std::string_view text);
//正規表現の [\p{P}\p{S}] (句読点と記号)
bool is_punctuation_or_symbol(char32_t c);

std::u32string to_code_points(std::string_view text);
std::string from_code_points(std::u32string_view text);

} // namespace concordia::shared
