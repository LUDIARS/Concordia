// Domain: request-desk
// Discord の依頼窓口 (TS 版 src/discord/desk.ts の写しのうち、投稿の受付・依頼スレッド・スレッドへの知らせ・催促)。
// 依頼窓口のチャンネルは TS 版と同じ discord_config の chores_channel_id。C++ 版はチャンネルを作らない・改名しない
// (無ければ受付をしないで起動時に知らせる)。チームの AI 依頼チャンネル (team-ai-requests) は写さない。
//   - 投稿 1 件 = 依頼 1 件 (受付キー discord:<guild>:<message>)。受付は Web と同じ DeskService::submit
//   - 依頼できるのは持ち主だけ (session_control は持ち主だけの capability)。ほかの人には TS 版と同じ文で答える
//   - 依頼ごとに投稿からスレッドを作り、受付・状態・カードの開閉・催促を出す。同じ知らせは discord_config の
//     比べて書く鍵 (desk_thread:・desk_notice:・desk_card:) で 1 回だけ出す。結果不明の投稿は繰り返さない
//   - 催促は依頼のカード (desk:<id>) のうちスレッドのあるものをスレッドへ、担当者 1 人だけをメンションして出す
//     (TS 版はセッションのカードだけをスレッドへ出した。C++ 版はセッションを持たないので依頼のカードを出す)
#pragma once
#include "control_cards/reminder.hpp"
#include "desk/service.hpp"
#include "notify/discord_config.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::desk {

//Gateway の MESSAGE_CREATE のうち受付に使う分
struct DeskMessage {
	std::string id;
	std::optional<std::string> guild_id;
	std::string channel_id;
	std::string content;
	std::string author_id;
	bool author_bot = false;
	bool webhook = false;
	bool system = false;
};

struct DeskDiscordPorts {
	DeskService* service = nullptr;
	notify::DiscordConfigRepository* config = nullptr;
	std::string guild_id;
	std::string channel_id;
	//依頼を出せる人 (持ち主)
	std::function<bool(const std::string& user_id)> allowed;
	//チャンネル (スレッド) へ送る。mention は 1 人だけ。送れたら true
	std::function<bool(const std::string& channel_id, const std::string& content, const std::optional<std::string>& mention)> send;
	//投稿への返事 (メンションしない)。送れたら true
	std::function<bool(const std::string& channel_id, const std::string& message_id, const std::string& content)> reply;
	//投稿からスレッドを作る (自動アーカイブ 10080 分)。作れたらスレッドの ID
	std::function<std::optional<std::string>(const std::string& channel_id, const std::string& message_id, const std::string& name)> start_thread;
	std::function<std::string(const std::string& path)> web_url;
	std::function<void(const std::string&)> log;
};

class DeskDiscord {
public:
	explicit DeskDiscord(DeskDiscordPorts ports);
	//依頼窓口のチャンネルの投稿か (スレッドの中の投稿は channel_id がスレッドなので外れる)
	[[nodiscard]] bool handles(const DeskMessage& message) const;
	void on_message(const DeskMessage& message);
	//依頼が変わった (状態の知らせ)
	void on_request(const DeskRequest& request);
	//依頼のカードが開いた・閉じた
	void on_card(const std::string& change, const control_cards::ControlCard& card);
	//催促の届け先。依頼のカードでスレッドがあれば "desk-thread:<id>"、それ以外は nullopt (次の届け先へ)
	std::optional<std::string> remind(const control_cards::ReminderInput& input);

private:
	bool post_once(const std::string& key, const std::optional<std::string>& thread, const std::string& content);
	void warn(const std::string& message) const;
	DeskDiscordPorts ports_;
};

//MESSAGE_CREATE の d から DeskMessage を読む。id・channel_id・author.id が無ければ nullopt
std::optional<DeskMessage> parse_desk_message_create(const lapilli::Json& data);

} // namespace concordia::desk
