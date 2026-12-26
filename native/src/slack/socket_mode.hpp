// Domain: chat-platforms
// Slack の Socket Mode に 1 本つなぎ続ける (Boost.Beast の WebSocket、TLS)。判断は SocketModeSession に任せ、ここは I/O だけ
// (計画の決定 35、P6e。TS 版は @slack/socket-mode に任せていた。Discord の Gateway と同じ分け方)。
//   - 繋ぐたびに open_url (apps.connections.open) で新しい URL をもらう。URL には ticket が載るので、ログには出さない
//   - 自前の I/O の糸 1 本で持つ。on_slash はその糸の上で呼ぶので、受け手は重い仕事をしない (作業の列へ回し、後で ack する)
//   - hello が来ないまま hello_timeout が過ぎたら繋ぎ直す。切れたら 1 秒から 60 秒まで倍に待つ (Slack が頼んだ繋ぎ直しは待たない)
//   - 黙った接続は WebSocket の ping で見つける (idle_timeout の半分で ping、idle_timeout 何も来なければ切る)
//   - link_disabled (アプリの Socket Mode が切られた) では繋ぎ直さず、warn に書いて止まる
#pragma once
#include "slack/socket_mode_session.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::slack {

struct SlackSocketOptions {
	//新しい Socket Mode の URL (使えなければ nullopt と理由)。I/O の糸の上で呼ぶ (HTTPS で待つ)
	std::function<std::optional<std::string>(std::string* why)> open_url;
	std::function<void(const SlashEnvelope&)> on_slash;
	std::function<void(const EventEnvelope&)> on_event;	//無ければ投稿・ボタンは受け取ったことだけを返す
	std::function<void(const std::string&)> warn;
	std::chrono::milliseconds connect_timeout{15000};
	std::chrono::milliseconds hello_timeout{30000};
	std::chrono::milliseconds idle_timeout{60000};
	std::chrono::milliseconds min_backoff{1000};
};

class SlackSocket {
public:
	explicit SlackSocket(SlackSocketOptions options);
	~SlackSocket();
	SlackSocket(const SlackSocket&) = delete;
	SlackSocket& operator=(const SlackSocket&) = delete;

	void start();
	//接続を閉じ、糸を止める (戻ったら on_slash はもう来ない)
	void stop();
	//envelope に答える (どの糸からでも。今の接続へ送る。payload が無ければ受け取ったことだけ)
	void ack(const std::string& envelope_id, const std::optional<lapilli::Json>& payload);
	//hello を受けて繋がっているか
	[[nodiscard]] bool connected() const;

	struct Impl;

private:
	std::unique_ptr<Impl> impl_;
};

} // namespace concordia::slack
