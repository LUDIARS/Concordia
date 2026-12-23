// /glab-unity-token (TS 版 src/discord/commands/glab-unity-token.ts、計画の決定 67)。打った本人のトークンだけを発行・一覧・失効する。
// 答えは本人にだけ見せ、平文は発行した 1 回だけ出す。
// Thread-safety: thread-safe
#pragma once
#include "notify/discord_interactions.hpp"
#include "unity_hub/tokens.hpp"

#include <memory>

namespace concordia::unity_hub {

notify::SlashCommand token_command(std::shared_ptr<TokenDesk> desk);

} // namespace concordia::unity_hub
