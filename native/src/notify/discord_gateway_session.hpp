// Domain: chat-platforms
// Discord の Gateway (v10, JSON) の 1 本のセッションの判断だけ (I/O は持たない)。
// TS 版は discord.js に任せていた部分を、Discord の Gateway の取り決めどおりに書く (計画の決定 30、P6b)。
//   - HELLO (op 10) で鼓動の間隔を知り、IDENTIFY (op 2) か、前のセッションがあれば RESUME (op 6) を送る
//   - DISPATCH (op 0) で seq を覚え、READY で session_id・resume_gateway_url・Bot と application の ID を覚える
//   - 鼓動 (op 1) に ACK (op 11) が返らないまま次の鼓動の時が来たら、死んだ接続として続きから繋ぎ直す
//   - RECONNECT (op 7) は続きから、INVALID_SESSION (op 9) は d が false なら最初から、1〜5 秒おいて繋ぎ直す
//   - 閉じた理由の符号が認証や intents の誤り (4004・4010〜4014) なら繋ぎ直さない
// トークンは IDENTIFY / RESUME の本文にだけ載せ、ログや例外の文言には出さない。
#pragma once
#include <lapilli/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::notify {

//GUILDS だけ (slash コマンドは intent が要らない)。人の投稿を読む機能 (P6c のチャットの中継) で足す
inline constexpr int kDiscordDefaultIntents = 1 << 0;

struct GatewayDispatch {
	std::string type;	//"INTERACTION_CREATE" など
	lapilli::Json data;
};

struct GatewayReconnect {
	bool resume = true;
	std::chrono::milliseconds delay{0};
};

struct GatewayEffects {
	std::vector<std::string> send;	//送る frame (JSON の文字列)
	std::optional<std::chrono::milliseconds> heartbeat_interval;	//鼓動を (改めて) 始める
	std::optional<std::chrono::milliseconds> first_heartbeat;	//最初の鼓動までの待ち (間隔 × ゆらぎ)
	std::optional<GatewayReconnect> reconnect;	//今の接続を閉じて繋ぎ直す
	bool fatal = false;	//繋ぎ直さない (認証の誤りなど)
	std::string reason;	//reconnect / fatal の理由 (英語の短い 1 行)
	std::vector<GatewayDispatch> dispatch;
	bool ready = false;	//READY か RESUMED を受けた
};

class GatewaySession {
public:
	//jitter は 0〜1 (最初の鼓動を間隔のどこで打つか)。テストでは決めた値を渡す
	GatewaySession(std::string token, int intents, double jitter);

	//新しい接続を開いた。続きから繋ぐかはこの後の HELLO で決める
	void opened();
	GatewayEffects on_text(const std::string& text);
	GatewayEffects on_heartbeat_due();
	//閉じた (符号が分からなければ 0)
	GatewayEffects on_closed(int close_code);

	//繋ぎ直し先 (READY で覚えた resume_gateway_url。無ければ nullopt)
	[[nodiscard]] std::optional<std::string> resume_url() const;
	[[nodiscard]] const std::optional<std::string>& bot_user_id() const { return bot_user_id_; }
	[[nodiscard]] const std::optional<std::string>& application_id() const { return application_id_; }
	[[nodiscard]] bool can_resume() const { return session_id_.has_value(); }
	//最初から繋ぎ直す (session を忘れる)
	void forget_session();

private:
	std::string heartbeat_frame() const;

	std::string token_;
	int intents_;
	double jitter_;
	std::optional<std::string> session_id_;
	std::optional<std::string> resume_url_;
	std::optional<std::int64_t> seq_;
	std::optional<std::string> bot_user_id_;
	std::optional<std::string> application_id_;
	bool awaiting_ack_ = false;
	bool hello_ = false;
};

//閉じた理由の符号が「繋ぎ直しても直らない」もの (Discord の Gateway Close Event Codes)
bool gateway_close_is_fatal(int close_code);
//続きから繋げないもの (4007 Invalid seq・4009 Session timed out)
bool gateway_close_needs_fresh_session(int close_code);

} // namespace concordia::notify
