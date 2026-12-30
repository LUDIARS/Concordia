// Domain: bug-bounty
// Discord の /bug (TS 版 src/discord/commands/bug.ts・bounty-{flow,followup,modal,report-channel}.ts。計画の決定 64、P9)。
//   report・amend: 入力の窓を開く (最初の応答でしか出せない) → 送信を受けて台帳へ書く
//   name・withdraw・appeal: 本人だけ。close: 権限者 (本社の管理職以上) だけ
// TS 版の Bot は Cc の口を HTTP で呼んだが、C++ 版は同じプログラムの中の受付を直に呼ぶ。
// Thread-safety: thread-safe
#pragma once
#include "bounty/flow.hpp"
#include "notify/discord_interactions.hpp"
#include "notify/test_forum_interaction.hpp"
#include "teams/guild.hpp"

namespace concordia::bounty {

struct DiscordDeps {
	Bounty* bounty = nullptr;
	std::string guild_id;
	std::function<std::vector<Project>()> projects;
	std::function<bool(const std::string& user_id)> is_authority;
	notify::ComponentResponder responder;
	std::function<bool(const std::string& channel_id, const std::string& text)> announce;	//メンションしない投稿
	std::function<void(const std::string&)> log;
};

notify::SlashCommand bug_command(DiscordDeps deps);
//バグ報告の窓の送信なら答えて true
bool handle_modal(const DiscordDeps& deps, const notify::ModalSubmit& submit);

//窓の data
Json report_modal(const std::string& project, const std::string& public_name);
Json amend_modal(const std::string& report_id);

//権限者への知らせを置くチャンネル (カテゴリの外の「バグ報告」)。無ければ作り、覚えた ID を discord_config に置く。
//権限者のチャンネルが未設定なら同じ場所にする。失敗は投げる
struct ChannelMemory {
	std::function<std::optional<std::string>(const std::string& key)> get;
	std::function<void(const std::string& key, const std::string& value)> set;
};
inline constexpr const char* kAuthorityChannelKey = "bounty_authority_channel_id";
std::string ensure_report_channel(const teams::Guild& guild, const ChannelMemory& memory);

} // namespace concordia::bounty
