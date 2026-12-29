// Domain: configuration
// この Cc の役 (spec/feature/session-run-relay.md)。動作モード (solo / org) とは別の軸。
//   single   1 台で全部やる (既定)
//   control  管制。別の PC のワーカー用 Cc からの取り次ぎを受ける
//   worker   ワーカー用。管制へ取り次ぐだけで、DB も画面も Bot も持たない
#pragma once
#include "config/env.hpp"

namespace concordia::config {

enum class Role { single, control, worker };

const char* role_name(Role role) noexcept;
//CONCORDIA_ROLE。知らない値は std::invalid_argument (起動しない)
Role read_role(const Env& env);

} // namespace concordia::config
