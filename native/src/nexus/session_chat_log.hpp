// Domain: nexus-intake
// 1 つの走行の会話を、見ている間だけ持つ入れ物と、文の整え方 (計画の決定 83、nexus-cc-intake.md 第 9 章)。
//   sanitize_message  鍵の形を伏せてから、約束の長さで切る (切る前に調べる。切れ目の鍵を見落とさないため)
//   ChatLog           id と rev で重なりを除き、seq の順に並べ、「この印の後に変わった文」を返す
// 入出力は無い。Thread-safety: 守りは無い。持ち主 (SessionChatRelay) が鍵の中で使う。
#pragma once
#include "federation/chat_frames.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace concordia::nexus {

inline constexpr std::string_view kSecretPlaceholder = "(鍵の形があるので隠しました)";
inline constexpr std::string_view kClipMark = "…(省略)";
inline constexpr std::size_t kChatTextChars = 16000;
inline constexpr std::size_t kChatToolNameChars = 64;
inline constexpr std::size_t kChatToolSummaryChars = 200;
inline constexpr std::size_t kChatToolErrorChars = 1000;
inline constexpr std::size_t kChatOptionChars = 200;

//鍵の形があれば全体を伏せ、max 文字を超えれば切って印を付ける (送る側が付けた印の分は超えてよい)
std::string sanitize_text(std::string text, std::size_t max);
//text・tool の各欄・prompt の選択肢を整える
void sanitize_message(federation::ChatMessage& message);

class ChatLog {
public:
	struct Reading {
		std::string cursor;
		bool reset = false;	//渡された印を知らない。messages は全部
		std::vector<federation::ChatMessage> messages;	//seq の順
	};

	//nonce は入れ物ごとに違う印。前の入れ物の印を見分ける
	explicit ChatLog(std::string nonce) : nonce_(std::move(nonce)) {}

	//新しい文か、今より大きい rev の文だけを入れる。入れたら true
	bool apply(federation::ChatMessage message);
	//文を全部捨て、前の印を無効にする
	void restart(std::string nonce);
	//つながり直した後の頭の文が、持っている文の続きか重なりか (違えば、間の文が抜けている)
	[[nodiscard]] bool continues(const std::vector<federation::ChatMessage>& messages) const;
	//いちばん古い文を捨てる
	void drop_oldest();
	[[nodiscard]] Reading read(const std::optional<std::string>& after) const;

	[[nodiscard]] std::size_t size() const { return messages_.size(); }
	[[nodiscard]] std::size_t bytes() const { return bytes_; }

private:
	struct Stored {
		federation::ChatMessage message;
		std::uint64_t change = 0;
		std::size_t bytes = 0;
	};
	using Key = std::pair<std::int64_t, std::string>;	//seq と id
	[[nodiscard]] std::optional<std::uint64_t> parse_cursor(const std::string& cursor) const;

	std::string nonce_;
	std::uint64_t change_ = 0;
	std::map<Key, Stored> messages_;
	std::unordered_map<std::string, std::int64_t> seq_by_id_;
	std::size_t bytes_ = 0;
};

} // namespace concordia::nexus
