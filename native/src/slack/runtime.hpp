// Domain: chat-platforms
// Slack をつなぐ (計画の決定 35、P6e)。TS 版 src/slack/bot.ts のうち残す部分 (決定 28 の A) だけ:
//   - 管制カードの催促の写しを Hub のチャンネルへ chat.postMessage で出す (持ち主の付いたカードは出さない)
//   - Socket Mode に繋ぎ (CONCORDIA_SLACK_SOCKET_MODE=1 のときだけ)、`/concordia` の stat / prs / help に答える
// slash コマンドは Socket Mode の I/O の糸では処理せず、作業の列 (1 本・16 件) へ回して ack で答える
// (Discord の interaction と同じ形)。列が満ちていれば、すぐ「混み合っています」で答える。
// 投稿・リアクション・ボタンは、受け手 (ナレッジフローとナレッジ検索) を置いたときだけ渡す。
// セッションのためのもの (チャンネルの作成・転記・注入・質問・Canvas・reaction workflow・delegation modal など、決定 28 の B) は写さない。
#pragma once
#include "control_cards/reminder.hpp"
#include "http/slow_lane.hpp"
#include "notify/discord_commands.hpp"
#include "slack/config.hpp"
#include "slack/socket_mode.hpp"
#include "slack/web_api.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::slack {

using Log = std::function<void(const std::string&)>;

inline constexpr std::string_view kReminderChannel = "slack";
//Slack は 3 秒のうちに ack が要る。列で待ちすぎた slash には中身を作らず「混み合っています」で答える
inline constexpr std::chrono::milliseconds kSlashAnswerBudget{2500};

struct RuntimeOptions {
	SlackConfig config;
	std::function<notify::StatInputs()> read_stat;
	std::function<std::string()> read_prs;	//`/concordia prs` の答え (無ければまだ使えないと答える)
	Log log;
	Fetch fetch;	//試験用 (無ければ lapilli::http::fetch)
	SlackSocketOptions socket;	//open_url・on_slash・warn は Runtime が埋める (時間の決めだけを試験で変える)
};

//Thread-safety: thread-safe (connected・team_id・post_reminder はどの糸からでも呼べる)。例外は receive_events で、start の前に置く。start と stop は持ち主の 1 本の糸から呼ぶ。再入: slash と event の処理から start・stop・connected を呼ばない (鍵か自分の糸を待つ)
class Runtime {
public:
	explicit Runtime(RuntimeOptions options);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	//Socket Mode を点けていれば繋ぎ始める。止めた後にもう一度始められる (start / stop / connected は 1 本の mutex で直列)
	void start();
	void stop();

	//投稿・リアクション・ボタンの受け手。start の前に置く。I/O の糸で呼ばれるので、受け手は列へ回してから ack する
	void receive_events(std::function<void(const EventEnvelope&)> handler) { on_event_ = std::move(handler); }
	//受け取ったことを返す
	void ack(const std::string& envelope_id);
	[[nodiscard]] const SlackWebApi& api() const { return api_; }

	//催促の写し。持ち主の付いたカードは出さない (false)。送れたら true
	bool post_reminder(const control_cards::ReminderInput& input) const;
	//Bot のワークスペース (auth.test で知る。分からなければもう一度聞く)
	std::optional<std::string> team_id();

	[[nodiscard]] const SlackConfig& config() const { return options_.config; }
	[[nodiscard]] bool connected() const;

private:
	void on_slash(const SlashEnvelope& envelope);

	RuntimeOptions options_;
	std::function<void(const EventEnvelope&)> on_event_;
	SlackWebApi api_;
	SlackWebApi quick_api_;	//slash の答えの中で使う auth.test (短く待つ)
	std::mutex team_mutex_;
	std::optional<std::string> team_;
	mutable std::mutex socket_mutex_;
	std::unique_ptr<http::SlowLane> lane_;
	std::unique_ptr<SlackSocket> socket_;
};

} // namespace concordia::slack
