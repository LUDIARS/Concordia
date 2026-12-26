// Domain: consultation
// 閉じた Discord チャンネルの作成と閲覧者の付け外し (TS 版 src/discord/private-channel-discord.ts。計画の決定 65、P9)。
// 個人相談 (/hideout) と報告用のプライベートチャンネルが共有する唯一の作成経路。
//   - 作成の要求に権限を含める (作ってから閉じる隙間を作らない)。カテゴリの権限の同期には頼らない
//   - 終わりは書き込みだけを止め、閲覧は残す
// 失敗はすべて例外 (teams::DiscordError)。文言に本文やトークンは含めない。
// Thread-safety: 状態を持たない
#pragma once
#include "teams/guild.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::private_rooms {

using lapilli::json::Json;

//カテゴリの ID の覚え (discord_config)
struct CategoryMemory {
	std::function<std::optional<std::string>()> get;
	std::function<void(const std::string& id)> set;
};

inline constexpr const char* kPrivateCategory = "プライベート";
inline constexpr const char* kPrivateCategoryKey = "private_category_id";
inline constexpr const char* kLegacyPrivateCategoryKey = "private_consult_category_id";	//統合の前。あれば引き継ぐ
inline constexpr const char* kHideoutCategory = "個人相談";
inline constexpr const char* kHideoutCategoryKey = "hideout_category_id";

//@everyone を閉じ、閲覧者と Bot だけを開ける
std::vector<teams::Overwrite> closed_overwrites(const std::string& guild_id, const std::string& bot_id, const std::vector<std::string>& viewers);

//カテゴリを用意する。「プライベート」は旧名「プライベート相談」を引き継いで名前を揃える
std::string ensure_category(const teams::Guild& guild, const std::string& bot_id, const CategoryMemory& memory, const std::string& name);

teams::Channel create_closed(const teams::Guild& guild, const std::string& bot_id, const std::string& category_id, const std::string& name,
	const std::vector<std::string>& viewers, const std::string& reason);

void grant_viewer(const teams::Guild& guild, const teams::Channel& channel, const std::string& user_id, const std::string& reason);

//Bot 以外の書き込みを止める。1 人が失敗しても残りを続け、最後に失敗した人数を投げる
void lock_channel(const teams::Guild& guild, const teams::Channel& channel, const std::string& bot_id, const std::function<void(const std::string&)>& log);

} // namespace concordia::private_rooms
