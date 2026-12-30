// Domain: org-dictionary
// 辞書に入れる文の中の、明らかな鍵の形を見つける (計画の決定 71)。見つけたら保存も配布もしない。
// 表示の前に伏せる shared/redact は「token: …」のような説明の文まで当たるので、保存を断る判断には使わない。ここは
//   鍵の頭 (sk-・ghp_・github_pat_・xox?-・AKIA・AIza・glpat-)、秘密鍵の見出し、JWT、Discord と Slack の webhook の URL、
//   秘密らしい名前に、長くて字と数字の混じる値が付いた物 (${NAME}・<token>・* だけの伏せ字は通す)
// だけに当てる。保険であって、これを通った文に秘密が無いとは言えない。
// Thread-safety: 純関数
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::dictionary {

struct SecretFinding {
	std::string reason;	//何の形か。値は入れない
	std::int64_t line = 1;	//1 から数える
};
std::optional<SecretFinding> find_secret(std::string_view content);
//JSON の中の文字列を全部見る (鍵の名前と値の組も「名前=値」として見る)
std::optional<SecretFinding> find_secret(const lapilli::json::Json& value);

} // namespace concordia::dictionary
