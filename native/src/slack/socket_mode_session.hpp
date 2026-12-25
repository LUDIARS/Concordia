// Slack の Socket Mode の 1 本の接続の判断だけ (I/O は持たない)。TS 版は @slack/socket-mode の SocketModeClient に任せていた
// (計画の決定 35、P6e)。Slack の Socket Mode の取り決めどおりに書く。
//   - hello を受けたら繋がった (hello の前に来た envelope も受けるが、hello が来ないまま時間が過ぎたら繋ぎ直す。I/O の側で数える)
//   - envelope (envelope_id を持つもの) はすぐ ack する。slash_commands だけは答えの本文を ack に載せるので、
//     受け手に渡して後で ack する (TS 版も slash の答えを ack の payload で返す)
//   - disconnect は新しい URL をもらって繋ぎ直す。reason が link_disabled (アプリの Socket Mode が切られた) なら繋ぎ直さない
//   - 閉じられたら繋ぎ直す (待ちは I/O の側で倍にしていく)
// response_url・トークン・本文はログや理由の文言に出さない。
#pragma once
#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace concordia::slack {

struct SlashEnvelope {
	std::string envelope_id;
	std::string command;	//"/concordia" など
	std::string text;
	std::string team_id;
	std::string channel_id;
	std::string user_id;
};

struct SocketEffects {
	std::vector<std::string> send;	//送る frame (ack の JSON の文字列)
	std::vector<SlashEnvelope> slash;	//受け手に渡す (受け手が ack する)
	bool hello = false;
	bool reconnect = false;	//今の接続を閉じ、新しい URL をもらって繋ぎ直す
	bool immediate = false;	//reconnect を待たずに (Slack が頼んだ繋ぎ直し)
	bool fatal = false;	//繋ぎ直さない
	std::string reason;	//reconnect / fatal の理由 (英語の短い 1 行)
};

class SocketModeSession {
public:
	SocketEffects on_text(const std::string& text);
	SocketEffects on_closed(int close_code);
	[[nodiscard]] bool got_hello() const { return hello_; }
	//新しい接続を開いた
	void opened() { hello_ = false; }

private:
	bool hello_ = false;
};

//{"envelope_id": id} か、payload を載せた {"envelope_id": id, "payload": payload}
std::string ack_frame(const std::string& envelope_id, const std::optional<lapilli::Json>& payload = std::nullopt);

} // namespace concordia::slack
