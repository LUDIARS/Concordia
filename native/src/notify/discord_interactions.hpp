// Discord の slash コマンドの受け口 (Gateway の INTERACTION_CREATE を受けて、REST で答える)。計画の決定 30、P6b。
//   - 決めたギルド (CONCORDIA_DISCORD_GUILD_ID) の外 (DM・別のギルド) からは断る
//   - 答えは既定で本人にだけ見せる (ephemeral)。メンションはしない
//   - defer のコマンドは先に「考え中」(type 5) を返してから、答えを元のメッセージの編集で送る
//     (TS 版の deferReply + editReply。外の口を読むので 3 秒に間に合わないことがある)
//   - コマンドの登録はギルドのコマンドを丸ごと置き換える (TS 版 registerGuildCommands と同じ PUT)。
//     TS 版のコマンドも消えるので、入れ替え (P10) までは CONCORDIA_DISCORD_REGISTER_COMMANDS=1 のときだけ行う
// interaction の token は URL にしか載せず、ログや例外の文言には出さない。
#pragma once
#include "notify/discord_rest.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::notify {

struct InteractionContext {
	std::string id;
	std::string token;
	std::string application_id;
	std::optional<std::string> guild_id;
	std::string channel_id;
	std::string user_id;
	std::string command;
	lapilli::Json options = lapilli::Json::array();	//data.options
};

struct InteractionReply {
	std::string content;
	bool ephemeral = true;
	//埋め込み (Discord の embed の配列)。空なら送らない。埋め込みがあって content が空なら content を送らない
	lapilli::Json embeds = lapilli::Json::array();
};

struct SlashCommand {
	std::string name;
	std::string description;
	lapilli::Json options = lapilli::Json::array();
	std::function<InteractionReply(const InteractionContext&)> run;
	bool defer = false;	//先に type 5 (本人にだけ見せる) を返し、答えは PATCH .../messages/@original で送る
};

//INTERACTION_CREATE の d が slash コマンド (type 2) なら読む。形が違えば nullopt
std::optional<InteractionContext> parse_command_interaction(const lapilli::Json& data);

class InteractionRouter {
public:
	InteractionRouter(std::vector<SlashCommand> commands, std::string guild_id, const DiscordRest& rest,
		std::function<void(const std::string&)> warn);

	//1 件に答える (作業の列の糸から呼ぶ。Gateway の I/O の糸からは呼ばない)
	void handle(const lapilli::Json& data) const;
	//答える中身だけを決める (テスト用)
	[[nodiscard]] InteractionReply decide(const InteractionContext& context) const;
	//PUT /applications/{app}/guilds/{guild}/commands の本文
	[[nodiscard]] lapilli::Json definitions() const;
	bool register_commands(const std::string& application_id) const;

private:
	[[nodiscard]] bool deferred(const InteractionContext& context) const;

	std::vector<SlashCommand> commands_;
	std::string guild_id_;
	const DiscordRest& rest_;
	std::function<void(const std::string&)> warn_;
};

inline constexpr std::string_view kInteractionOutsideGuild = "このサーバではこの操作は利用できません。";
inline constexpr std::string_view kInteractionUnknownCommand = "このコマンドは今の Concordia にはありません。";
inline constexpr std::string_view kInteractionFailed = "コマンドを処理できませんでした。少し待ってからもう一度試してください。";

} // namespace concordia::notify
