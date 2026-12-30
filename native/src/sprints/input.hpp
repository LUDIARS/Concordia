// Domain: sprint-dialogues
// スプリントの確認カードのボタンと、理由を書く窓 (TS 版 src/discord/sprint-dialogues-input.ts。計画の決定 62、P9)。
// 答えは台帳に置くだけで、本人とチームの権限は Actio が確かめてから反映する。
// Thread-safety: handle は thread-safe
#pragma once
#include "notify/test_forum_interaction.hpp"
#include "sprints/ledger.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::sprints {

struct InputDeps {
	Ledger* ledger = nullptr;
	std::string guild_id;
	std::function<bool(const std::string& user_id)> allowed;
	std::function<std::int64_t()> now_ms;
	std::function<std::string()> new_uuid;
};

//答えの callback ({type, data})。スプリントの物でなければ nullopt
std::optional<Json> answer_button(const InputDeps& deps, const notify::ComponentInteraction& press);
std::optional<Json> answer_modal(const InputDeps& deps, const notify::ModalSubmit& submit);

} // namespace concordia::sprints
