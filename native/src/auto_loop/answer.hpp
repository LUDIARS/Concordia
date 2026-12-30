// Domain: auto-loop
// 人の返事の読み方。「承認」「断る」「承認: 条件の文」だけを決まった返事と読み、迷う返事は承認にしない。
// Nexus は判断カードの返事をこの読み方で読み、Cc は「承認済み」と届いた作業の返事を同じ読み方で確かめ直す (計画の決定 87)。
// Thread-safety: 純関数だけ。
#pragma once
#include <string_view>

namespace concordia::auto_loop {

enum class Decision { Approve, Decline, Unclear };
Decision read_answer(std::string_view text);

} // namespace concordia::auto_loop
