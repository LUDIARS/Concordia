// Discord のサーバー (ギルド) を REST で読み書きする口 (計画の決定 61、P9)。TS 版は discord.js の Guild の写しを使ったが、
// C++ 版は写しを持たず、要るときに読む。権限と役職の上下の決まりは discord.js と同じ。
// Thread-safety: 値のように使う (状態を持たない)。1 つの Guild を複数の糸で使ってよい
#pragma once
#include "notify/discord_rest.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::teams {

using lapilli::json::Json;

namespace permission {
inline constexpr std::uint64_t administrator = 1ULL << 3;
inline constexpr std::uint64_t add_reactions = 1ULL << 6;
inline constexpr std::uint64_t view_channel = 1ULL << 10;
inline constexpr std::uint64_t send_messages = 1ULL << 11;
inline constexpr std::uint64_t embed_links = 1ULL << 14;
inline constexpr std::uint64_t attach_files = 1ULL << 15;
inline constexpr std::uint64_t read_message_history = 1ULL << 16;
inline constexpr std::uint64_t mention_everyone = 1ULL << 17;
inline constexpr std::uint64_t manage_roles = 1ULL << 28;
inline constexpr std::uint64_t manage_webhooks = 1ULL << 29;
inline constexpr std::uint64_t manage_threads = 1ULL << 34;
inline constexpr std::uint64_t create_public_threads = 1ULL << 35;
inline constexpr std::uint64_t create_private_threads = 1ULL << 36;
inline constexpr std::uint64_t send_messages_in_threads = 1ULL << 38;
inline constexpr std::uint64_t all = ~0ULL;
} // namespace permission

enum class ChannelType { text = 0, category = 4, announcement = 5, announcement_thread = 10, public_thread = 11, private_thread = 12, forum = 15 };

//REST が断った・届かなかった。文言に本文やトークンは含めない
class DiscordError : public std::runtime_error {
public:
	explicit DiscordError(const notify::DiscordCallResult& result);
	int status = 0;	//届かなければ 0
	std::optional<std::int64_t> code;

	[[nodiscard]] bool unknown_member() const { return code == 10007; }
	[[nodiscard]] bool unknown_channel() const { return code == 10003; }
};

struct Role {
	std::string id;
	std::string name;
	std::uint64_t permissions = 0;
	std::int64_t position = 0;
	bool managed = false;
	bool mentionable = false;
	bool hoist = false;
};
//a が b より上か (位置が同じなら ID の小さい方が上)
bool is_above(const Role& a, const Role& b);

struct GuildInfo {
	std::string id;
	std::string owner_id;
	std::vector<Role> roles;

	[[nodiscard]] const Role* role(const std::string& role_id) const;
	//サーバー全体での権限 (持ち主と管理者はすべて)
	[[nodiscard]] std::uint64_t permissions_of(const std::string& user_id, const std::vector<std::string>& role_ids) const;
	//持っている役職のうち一番上 (無ければ @everyone)
	[[nodiscard]] const Role* highest(const std::vector<std::string>& role_ids) const;
};

struct Overwrite {
	std::string id;
	bool member = false;	//false は役職
	std::uint64_t allow = 0;
	std::uint64_t deny = 0;
	bool operator==(const Overwrite&) const = default;
};

struct Channel {
	std::string id;
	int type = 0;
	std::string name;
	std::string guild_id;
	std::optional<std::string> parent_id;
	std::vector<Overwrite> overwrites;
	bool locked = false;	//スレッドだけ

	[[nodiscard]] bool is(ChannelType wanted) const { return type == static_cast<int>(wanted); }
	[[nodiscard]] bool is_thread() const { return is(ChannelType::announcement_thread) || is(ChannelType::public_thread) || is(ChannelType::private_thread); }
	//このチャンネルでの権限 (base は GuildInfo::permissions_of)
	[[nodiscard]] std::uint64_t permissions_of(const GuildInfo& guild, const std::string& user_id, const std::vector<std::string>& role_ids) const;
};

struct Member {
	std::string user_id;
	std::string username;
	std::optional<std::string> global_name;
	std::optional<std::string> nickname;
	std::vector<std::string> roles;
	std::optional<std::string> avatar{};	//利用者の絵の hash
	std::optional<std::string> guild_avatar{};	//このサーバーだけの絵の hash

	//このサーバーでの表示名
	[[nodiscard]] const std::string& display_name() const { return nickname ? *nickname : global_name ? *global_name : username; }
};
//GET /guilds/{id}/members の 1 行
Member parse_member(const Json& row);

struct NewChannel {
	std::string name;
	ChannelType type = ChannelType::text;
	std::optional<std::string> parent_id;
	std::vector<Overwrite> overwrites;
	std::string topic{};	//空なら付けない
};

//失敗はすべて DiscordError
class Guild {
public:
	Guild(std::shared_ptr<const notify::DiscordRest> rest, std::string id) : rest_(std::move(rest)), id_(std::move(id)) {}
	[[nodiscard]] const std::string& id() const { return id_; }

	[[nodiscard]] GuildInfo info() const;	//持ち主と役職
	[[nodiscard]] std::vector<Channel> channels() const;
	[[nodiscard]] std::vector<Channel> active_threads() const;	//Bot から見える、閉じていないスレッド
	[[nodiscard]] std::optional<Channel> channel(const std::string& channel_id) const;	//無い・別のサーバーなら nullopt
	Channel create_channel(const NewChannel& channel, const std::string& reason = {}) const;
	void rename_channel(const std::string& channel_id, const std::string& name) const;
	void move_channel(const std::string& channel_id, const std::optional<std::string>& parent_id, const std::string& reason) const;	//nullopt はカテゴリの外
	void set_overwrite(const std::string& channel_id, const Overwrite& overwrite, const std::string& reason) const;
	void replace_overwrites(const std::string& channel_id, const std::vector<Overwrite>& overwrites, const std::string& reason) const;	//全部を置き換える
	void delete_overwrite(const std::string& channel_id, const std::string& target_id, const std::string& reason) const;

	void create_role(const std::string& name, const std::string& reason) const;	//権限の無い、目立たない役職
	void change_member_role(const std::string& user_id, const std::string& role_id, bool add, const std::string& reason) const;
	[[nodiscard]] Member member(const std::string& user_id) const;
	[[nodiscard]] std::vector<Member> members() const;	//全員 (1000 人ずつ)
	[[nodiscard]] std::string bot_user_id() const;

	//新しい順に 100 件まで。before より古い物
	[[nodiscard]] std::vector<Json> messages(const std::string& channel_id, const std::optional<std::string>& before) const;
	//送った投稿 (Discord の message)
	Json send(const std::string& channel_id, const Json& message) const;
	void edit(const std::string& channel_id, const std::string& message_id, const Json& message) const;

private:
	Json request(const std::string& method, const std::string& path, const std::optional<Json>& body = std::nullopt, const std::string& reason = {}) const;
	[[nodiscard]] std::string path(const std::string& rest) const { return "/guilds/" + id_ + rest; }

	std::shared_ptr<const notify::DiscordRest> rest_;
	std::string id_;
};

} // namespace concordia::teams
