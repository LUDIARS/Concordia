// Discord の slash コマンドの受け口 (Gateway の INTERACTION_CREATE を受けて、REST で答える)。計画の決定 30、P6b。
//   - 決めたギルド (CONCORDIA_DISCORD_GUILD_ID) の外 (DM・別のギルド) からは断る
//   - 答えは既定で本人にだけ見せる (ephemeral)。メンションはしない
//   - defer のコマンドは先に「考え中」(type 5) を返してから、答えを元のメッセージの編集で送る
//     (TS 版の deferReply + editReply。外の口を読むので 3 秒に間に合わないことがある)。
//     起動の切り替えのように分単位で掛かるコマンドは、考え中の後の仕事を別の列に積む (SlashCommand::post、P7f)
//   - コマンドの登録はギルドのコマンドを丸ごと置き換える (TS 版 registerGuildCommands と同じ PUT)。
//     TS 版のコマンドも消えるので、入れ替え (P10) までは CONCORDIA_DISCORD_REGISTER_COMMANDS=1 のときだけ行う
// interaction の token は URL にしか載せず、ログや例外の文言には出さない。
#pragma once
#include "notify/discord_rest.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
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
	std::uint64_t member_permissions = 0;	//このチャンネルでの利用者の権限 (member.permissions)
	std::string command;
	bool completing = false;	//入力の候補を聞かれている (type 4)。答えは choices だけ
	lapilli::Json options = lapilli::Json::array();	//data.options
	lapilli::Json resolved = lapilli::Json::object();	//data.resolved (選ばれた利用者などの中身)
	//defer のコマンドで、答えの前に途中の文を出す (元のメッセージを書き換える。TS 版の途中の editReply)
	std::function<void(const std::string& content)> edit;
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
	std::optional<std::string> default_member_permissions;	//既定で使える権限 (Discord の側で隠す。判定は run / guard でもする)
	bool guild_only = false;	//DM に出さない
	bool defer = false;	//先に type 5 を返し、答えは PATCH .../messages/@original で送る
	bool defer_public = false;	//defer の「考え中」と答えをチャンネルの皆に見せる (TS 版の deferReply() / ephemeral:false)
	//時間の掛かるコマンド: 考え中を返した後の仕事 (run と答えの送信) を別の列に積む。積めなければ false。
	//積まずにその場で動かすときは job をすぐ呼んで true を返す。無ければ受けた糸で動かす
	std::function<bool(const InteractionContext&, std::function<void()> job)> post;
	//考え中を返す前の門 (TS 版の特権コマンドの判定)。答えを返せば defer せずに本人にだけ見せてそれで終える
	std::function<std::optional<InteractionReply>(const InteractionContext&)> guard;
	//窓を開くコマンド: 最初の応答として出す窓 (type 9 の data)。null なら run で答える。defer とは一緒に使えない
	std::function<lapilli::Json(const InteractionContext&)> modal;
	//入力の候補 ({name, value} の配列、25 件まで)
	std::function<lapilli::Json(const InteractionContext&)> choices;
};

//今打っている欄 (focused) の文字。副コマンドの中も見る。無ければ空
std::string focused_value(const lapilli::Json& options);

//INTERACTION_CREATE の d が slash コマンド (type 2) か、その入力の候補 (type 4) なら読む。形が違えば nullopt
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
	//1 件ずつ足す (POST)。そのサーバーにあるほかのコマンドは消さない
	bool add_commands(const std::string& application_id) const;
	[[nodiscard]] const std::string& guild_id() const { return guild_id_; }

private:
	[[nodiscard]] const SlashCommand* find(const InteractionContext& context) const;
	void complete(const InteractionContext& context, const SlashCommand* command) const;
	//最初の応答。失敗は記録する
	void callback(const InteractionContext& context, int type, lapilli::Json data) const;
	void send_original(const InteractionContext& context, const InteractionReply& reply) const;

	std::vector<SlashCommand> commands_;
	std::string guild_id_;
	const DiscordRest& rest_;
	std::function<void(const std::string&)> warn_;
};

inline constexpr std::string_view kInteractionOutsideGuild = "このサーバではこの操作は利用できません。";
inline constexpr std::string_view kInteractionUnknownCommand = "このコマンドは今の Concordia にはありません。";
inline constexpr std::string_view kInteractionFailed = "コマンドを処理できませんでした。少し待ってからもう一度試してください。";
inline constexpr std::string_view kInteractionBusy = "ほかの操作を処理中です。少し待ってからもう一度試してください。";

} // namespace concordia::notify
