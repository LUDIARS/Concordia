// C++ 版で残す Discord の slash コマンド (計画の決定 28・30)。
//   - /budget: TS 版と同じ案内の文 (数値は出さない、依頼者の ID は読まない)
//   - /stat: TS 版はセッションの集計 (/v1/stat) を出したが、C++ 版の Cc はセッションを持たないので、
//     Cc 自身の状態 (Hub のサービスの表示・共有の開いた管制カードの数) を出す。持ち主の付いたものは出さない
// 他の残すコマンド (/bug・/confirm・/projects・/prs・/rv-prs・/team-goal・/team-role) は、
// 読む口を P7 で移すときに足す。
#pragma once
#include "notify/discord_interactions.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <string>

namespace concordia::notify {

inline constexpr std::string_view kSelfBudgetGuidance =
	"AI の相談の上限と、いまどれだけ使っているかは、管理者が管理の画面で確かめて伝えます。知りたいときは管理者に問い合わせてください。"
	"(この Bot では数値を出しません)";

SlashCommand budget_command();

struct StatInputs {
	std::string mode;	//"solo" / "org"
	lapilli::Json hub = lapilli::Json::object();	//HubBoard::snapshot (誰でもない人として)
	std::optional<std::size_t> open_cards;	//共有の開いた管制カード (DB が無ければ nullopt)
};

std::string render_stat(const StatInputs& inputs);
SlashCommand stat_command(std::function<StatInputs()> read);

} // namespace concordia::notify
