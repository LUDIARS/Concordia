// Domain: nexus-intake
// Cc の AI との会話を開くときに、chat-open で Nexus へ渡す決まりの文 (spec/feature/cc-assistant-chat.md 第 2 章)。
// Thread-safety: 純関数。
#pragma once
#include <string>

namespace concordia::nexus {

std::string assistant_guide();

} // namespace concordia::nexus
