// Domain: review-relay
// 審査の頼みの形 (spec/feature/review-relay.md 第 3 章)。管制が受ける時と、子が Revisor に渡す直前の、両方で確かめる。
//   submit  {repository, headRef, title, body, baseRef?, author?}   枝を審査に出す
//   review  {localPrId, headSha}                                    もうある PR の審査をやり直す。headSha は、頼んだ人が見た head
// マージ・取り下げ・優先の枠・審査の飛ばしは、形が無いので頼めない。
#pragma once
#include <lapilli/json.hpp>

#include <expected>
#include <string>
#include <string_view>

namespace concordia::review_relay {

using lapilli::Json;

inline constexpr const char* kContract = "cc-review-relay/1";
inline constexpr const char* kSubmit = "submit";
inline constexpr const char* kReview = "review";

//文字列なら値、ほかは空
std::string text_of(const Json& object, const char* name);
bool is_local_pr_id(std::string_view text);
bool is_commit(std::string_view text);
//項目をそろえた頼み。だめなら、悪い項目の名前だけ (値は載せない)
std::expected<Json, std::string> read_ask(std::string_view kind, const Json& ask);

} // namespace concordia::review_relay
