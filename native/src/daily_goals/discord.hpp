// Domain: daily-goal-run
// デイリーゴールの Discord の面 (TS 版 src/discord/{daily-goal-discord,daily-goal-post-intake}.ts。計画の決定 71、P9)。
//   - カテゴリの外の「デイリーゴール」チャンネルを用意し、そこへの人の投稿・編集と、聞き返しのスレッドでの返信を受ける
//   - カードは 1 つにつき 1 通で、同じ投稿を書き換える。新しい投稿は「これから送る」を先に置いてから送る。
//     結果が分からなければ、末尾の印を持つ Bot 自身の投稿を探し、見つからない間は送り直さない
//   - 考える仕事を環境に委託しているときは、読み取りに何時間も掛かることがあるので、待つ投稿は脇に置いて次の投稿を扱う。
//     待っていることと、書式で書けばすぐ登録できることをスレッドに返す。同じ下書きに補足が届いたら、新しい本文で読み直す
//   - 不調の知らせはゴールのスレッドへ (無ければカードへの返信)、投稿者 1 人だけをメンションして出す。結果が分からなければ送り直さない
// Thread-safety: deliver は 1 本の糸から。on_message と advance も同じ 1 本の糸 (deliver と別でよい) から。ほかは別の糸でもよい
#pragma once
#include "daily_goals/service.hpp"
#include "notify/test_forum_interaction.hpp"
#include "teams/guild.hpp"

#include <atomic>
#include <deque>

namespace concordia::daily_goals {

struct DiscordDeps {
	std::shared_ptr<const notify::DiscordRest> rest;
	std::string guild_id;
	Service* service = nullptr;
	std::function<std::optional<std::string>()> saved_channel;	//覚えたチャンネル
	std::function<void(const std::string& channel_id)> save_channel;
	std::function<std::optional<staff::StaffRole>(const std::string& user_id)> role_of;
	std::function<bool()> enabled;	//設定の workflow.daily_goal
	std::function<std::int64_t()> now_ms;
	std::function<void()> deliver_soon;	//ボタンの後にすぐ届ける
	std::function<void(const std::string&)> log;
};

//受ける投稿。parent_id はスレッドの親 (スレッドでなければ nullopt)
struct Message {
	std::string id;
	std::string channel_id;
	std::optional<std::string> parent_id;
	std::string content;
	std::string author_id;
	bool edited = false;
};

class DiscordSurface {
public:
	explicit DiscordSurface(DiscordDeps deps);

	//MESSAGE_CREATE・MESSAGE_UPDATE の d。このチャンネル (とスレッド) の物なら true。人の投稿なら out に入れる
	bool takes(const Json& data, bool edited, const std::optional<std::string>& parent_id, std::optional<Message>& out) const;
	//投稿を受けた順に扱う。前の投稿の読み取りを待つ間は、次の投稿を始めない (委託しているときは、待たずに次を扱う)
	void on_message(Message message);
	//待っている読み取りの続きを進める。まだ待っていれば true
	bool advance();
	//前の起動で読み取りを待っていた投稿を続ける。糸を動かす前に 1 度だけ呼ぶ
	void restore();
	[[nodiscard]] bool waiting() const { return waiting_; }
	//「dg:」のボタンなら答えて true
	bool press(const notify::ComponentInteraction& interaction, const notify::ComponentResponder& responder);
	//溜まっている分を届ける。失敗は表とログに残し、例外は外へ出さない
	void deliver();

private:
	[[nodiscard]] Actor actor_of(const std::string& user_id, const std::string& channel_id, const std::optional<std::string>& message_id) const;
	[[nodiscard]] std::string channel_id() const;
	bool ensure_channel();
	IntakeResult take(const Message& message);
	//脇に置いて、答えを待っている投稿
	struct Aside {
		Message message;
		Reading reading;
		std::int64_t since = 0;
		bool told = false;
	};
	void set_aside(Message message, Reading reading);
	void drop_aside(const std::string& draft_id);
	void advance_aside();
	void answer(const Message& message, const IntakeResult& result);
	std::string start_thread(const Message& message) const;
	void run();
	void reconcile_unknown(const std::string& channel);
	void deliver_card(const std::string& channel, const Card& card);
	void deliver_alert(const std::string& channel, const Alert& alert);
	std::string press_answer(const notify::ComponentInteraction& interaction);

	DiscordDeps deps_;
	teams::Guild guild_;
	mutable std::mutex mutex_;
	std::string channel_id_;	//受けるチャンネル。まだ無ければ空
	std::deque<Message> inbox_;	//まだ扱っていない投稿。先頭は読み取りを待っていることがある
	std::optional<Reading> reading_;	//inbox_ の先頭の読み取り
	std::deque<Aside> aside_;	//下書きごとに 1 つ
	std::atomic<bool> waiting_{false};
	bool channel_ready_ = false;	//起動の後に確かめたか
	std::int64_t next_channel_try_ = 0;
	std::string bot_id_;
};

} // namespace concordia::daily_goals
