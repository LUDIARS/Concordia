// Domain: nexus-intake
// 本人がセッションへ送った物 (文・答え・操作) の結果の控え (nexus-cc-intake.md 9.2・9.4)。
//   - 同じ request_id は 1 度だけ送る。もう一度来たら今の結果を返す (10 分覚える)
//   - 30 秒答えが無いか、途中で切れたら unknown。勝手には送り直さない。後から答えが届けば、その結果に直す
//   - つながっていなくて送れなかった物 (unsent) だけは、同じ request_id でもう一度送れる
// 送った文は覚えない。同じ番号で違う中身が来たのを見分けるために、中身のハッシュだけを持つ。
// 入出力は無い。Thread-safety: 守りは無い。持ち主 (SessionChatRelay) が鍵の中で使う。
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace concordia::nexus {

struct ChatRequestLimits {
	std::int64_t answer_timeout_ms = 30'000;
	std::int64_t remember_ms = 10LL * 60 * 1000;
	std::size_t remembered_per_user = 300;
	std::size_t pending_per_user = 20;
};

struct ChatRequest {
	std::string request_id;
	std::string site_id;
	std::string kind;	//send / reply / control / open
	std::string digest;	//宛先と中身の SHA-256
	std::string result = "pending";	//pending / accepted / rejected / unknown
	std::optional<std::string> reason;
	std::optional<std::string> run_id;	//open で開いた走行
	bool unsent = false;	//拠点につながっていなくて、出していない
	std::int64_t submitted_at_ms = 0;
};

class ChatRequestBook {
public:
	enum class Admission { Send, Known, Reused, Full };

	explicit ChatRequestBook(ChatRequestLimits limits) : limits_(limits) {}

	//Send なら控えを pending で作る。Known は前に送った同じ物、Reused は同じ番号で中身が違う物
	Admission admit(const std::string& user_id, ChatRequest request, std::int64_t now_ms);
	[[nodiscard]] std::optional<ChatRequest> find(const std::string& user_id, const std::string& request_id) const;
	//答えが届いた。その拠点へ送った物だけに効く
	void settle(const std::string& site_id, const std::string& request_id, const std::string& result, const std::optional<std::string>& reason);
	//開いてもらった会話の答え。待っていた物に効いたら true (二度目と、忘れた物は false)
	bool settle_open(const std::string& site_id, const std::string& request_id, const std::string& result, const std::optional<std::string>& reason, const std::optional<std::string>& run_id);
	//出せなかった (送り先につながっていない)
	void mark_unsent(const std::string& user_id, const std::string& request_id);
	//その拠点の待ちを unknown にする (切れた)
	void lose(const std::string& site_id);
	//答えの期限と、覚える期限を見る
	void expire(std::int64_t now_ms);

private:
	using Key = std::pair<std::string, std::string>;	//利用者と request_id
	ChatRequestLimits limits_;
	std::map<Key, ChatRequest> requests_;
};

} // namespace concordia::nexus
