// Domain: federation
// セッションの会話のフレーム (spec/feature/nexus-cc-intake.md 第 9 章、計画の決定 83)。
//   Cc → Nexus (書き出すだけ): chat-watch / chat-unwatch / chat-send / chat-reply / chat-control / chat-open
//   Nexus → Cc (読むだけ):     chat-snapshot / chat-messages / chat-ack / chat-closed / chat-opened
// 受ける側は寛大にする: 知らない鍵は無視し、形の違う文は 1 件だけ除いて数え、枠の全体が読めないときだけ断る。
// 長すぎる文と欄は、鍵の形を調べてから中継 (nexus/session_chat_text) が切る。ここで切ると、切れ目の鍵を見落とす。
// 会話の本文は、誤りの文にも記録にも入れない。
// Thread-safety: 状態を持たない関数と、値だけの型。
#pragma once
#include <lapilli/json.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::federation {

inline constexpr std::size_t kChatMaxMessagesPerFrame = 200;	//chat-watch の limit の上限。約束は chat-messages が 50 件まで
inline constexpr std::size_t kChatMaxTextChars = 8000;	//人が送る文
inline constexpr std::size_t kChatMaxOptions = 12;
inline constexpr std::size_t kChatMaxPromptId = 200;

struct ChatWatchFrame {
	std::string request_id;
	std::string run_id;
	std::string user_id;
	int limit = 100;	//1〜200
};
struct ChatUnwatchFrame {
	std::string run_id;
};
struct ChatSendFrame {
	std::string request_id;
	std::string run_id;
	std::string user_id;
	std::string text;
	std::int64_t sent_at = 0;
};
struct ChatReplyFrame {
	std::string request_id;
	std::string run_id;
	std::string user_id;
	std::string prompt_id;
	std::vector<int> choices;	//選んだ番号 (0 から)。無ければ空の配列で送る
	std::optional<std::string> text;
	std::int64_t sent_at = 0;
};
struct ChatControlFrame {
	std::string request_id;
	std::string run_id;
	std::string user_id;
	std::string action;	//interrupt / end
	std::int64_t sent_at = 0;
};

//Cc の AI との会話に使うセッションを、本人の Nexus に開いてもらう (spec/feature/cc-assistant-chat.md)
struct ChatOpenFrame {
	std::string request_id;
	std::string user_id;
	std::string instructions;	//Cc が決めた、AI への決まり
	std::string access_token;	//この会話だけの資格。ログにも誤りの文にも出さない
	std::int64_t sent_at = 0;
};

struct ChatTool {
	std::string name;
	std::optional<bool> ok;	//まだ終わっていない道具は無し
	std::optional<std::string> summary;
	std::optional<std::string> error;
};
struct ChatPrompt {
	std::string id;
	std::vector<std::string> options;
	bool multiple = false;
	bool answered = false;
};
struct ChatMessage {
	std::string id;
	std::int64_t rev = 0;
	std::int64_t seq = 0;
	std::string role;	//user / assistant / thinking / tool / task / question / permission / system
	std::string text;
	std::int64_t created_at = 0;
	std::optional<ChatTool> tool;	//role が tool のときだけ
	std::optional<ChatPrompt> prompt;	//role が question か permission のときだけ
};
struct ChatSnapshotFrame {
	std::string request_id;	//無ければ空
	std::string run_id;
	std::optional<std::string> state;
	std::vector<ChatMessage> messages;
	std::size_t skipped = 0;	//読めずに除いた文の数
	bool more = false;
	bool truncated = false;
};
struct ChatMessagesFrame {
	std::string run_id;
	std::optional<std::string> state;
	std::vector<ChatMessage> messages;
	std::size_t skipped = 0;
};
struct ChatAckFrame {
	std::string request_id;
	std::string result;	//accepted / rejected / unknown
	std::optional<std::string> reason;
};
struct ChatClosedFrame {
	std::string run_id;
	std::string reason;	//ended / not_found / not_owner / not_supported。知らない語はそのまま、語の形でなければ unknown
};

struct ChatOpenedFrame {
	std::string request_id;
	std::string result;	//accepted / rejected / unknown
	std::optional<std::string> reason;
	std::optional<std::string> run_id;	//accepted のときだけ
};

//chat- で始まる種類 (知らない物も含む)。会話の旗が切のときに、静かに捨てるために使う
bool is_chat_type(std::string_view type);

//Nexus から届くフレームを読む。読めなければ frame_reader::Error (欄の道だけ)
ChatSnapshotFrame read_chat_snapshot(const lapilli::Json& input);
ChatMessagesFrame read_chat_messages(const lapilli::Json& input);
ChatAckFrame read_chat_ack(const lapilli::Json& input);
ChatClosedFrame read_chat_closed(const lapilli::Json& input);
ChatOpenedFrame read_chat_opened(const lapilli::Json& input);

//約束の 9.3 の文の形。画面へもこの形のまま返す
lapilli::Json chat_message_json(const ChatMessage& message);

lapilli::Json to_json(const ChatWatchFrame& frame);
lapilli::Json to_json(const ChatUnwatchFrame& frame);
lapilli::Json to_json(const ChatSendFrame& frame);
lapilli::Json to_json(const ChatReplyFrame& frame);
lapilli::Json to_json(const ChatControlFrame& frame);
lapilli::Json to_json(const ChatSnapshotFrame& frame);
lapilli::Json to_json(const ChatMessagesFrame& frame);
lapilli::Json to_json(const ChatAckFrame& frame);
lapilli::Json to_json(const ChatClosedFrame& frame);
lapilli::Json to_json(const ChatOpenFrame& frame);
lapilli::Json to_json(const ChatOpenedFrame& frame);

} // namespace concordia::federation
