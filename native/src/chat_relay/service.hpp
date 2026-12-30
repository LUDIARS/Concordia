// Domain: discord-chat-relay
// 冪等の記録 → 中継トークン → 転送 → 応答の検証 → LINE への push の依頼
// (TS 版 src/discord-chat-relay/message-ledger.ts・relay-service.ts の写し。
// spec/feature/discord-chat-relay.md §転送・§サービスの応答と Discord への投稿・§お知らせチャンネル、DCR-INV-03・07・09・15)。
// Discord には依存しない。設定と中継トークンは呼び出しごとに読む (保存すると再起動なしで効く)。
// 結果は種別だけを返し、ログと投稿は呼び出し側 (chat_relay/surface) が持つ。
// 送信器は LINE と同じ line_webhook::relay_http (接続から応答本文の読み終わりまで 5 秒、再送・キューイングなし)。
// 同じ messageId は転送の前に記録するので、結果不明 (タイムアウト・接続失敗) でも再送しない。記録はプロセス内で、古いものから捨てる。
#pragma once
#include "chat_relay/payload.hpp"
#include "chat_relay/routing.hpp"
#include "chat_relay/targets.hpp"
#include "line_webhook/notice_push.hpp"
#include "line_webhook/relay.hpp"

#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace concordia::chat_relay {

inline constexpr std::size_t kDefaultLedgerCapacity = 5000;

//同じ messageId を 1 回だけ転送するための記録 (DCR-INV-03)。糸をまたいで使える
//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class MessageLedger {
public:
	explicit MessageLedger(std::size_t capacity = kDefaultLedgerCapacity) : capacity_(capacity) {}
	//初めての messageId なら記録して true、既に記録済みなら false
	bool claim(const std::string& message_id);

private:
	std::mutex mutex_;
	std::size_t capacity_;
	std::set<std::string> seen_;
	//挿入順 (先頭が最も古い)
	std::deque<std::string> order_;
};

//ログに出してよい失敗の種別 (DCR-INV-09)。本文・名前・トークンは含めない
enum class Failure { relay_token_missing, upstream_status, timeout, connect, response_too_large, invalid_response };
const char* failure_name(Failure failure);

enum class ResultKind { replied, duplicate, failed };

struct ChatResult {
	ResultKind kind = ResultKind::failed;
	std::string target;
	std::vector<std::string> replies;
	Failure failure = Failure::connect;
	std::optional<int> status;
};

struct NoticeResult {
	ResultKind kind = ResultKind::failed;
	std::string target;
	std::vector<std::string> replies;
	//push は linePush が 1 件以上のときだけ。頼まなかったときは nullopt
	std::optional<line_webhook::NoticePushReport> line_push;
	Failure failure = Failure::connect;
	std::optional<int> status;
};

struct ServiceDeps {
	std::function<std::vector<Target>()> targets;
	//target の中継トークン。未設定・復号できない値は nullopt
	std::function<std::optional<std::string>(const std::string& target)> relay_token;
	//テストでは差し替える。無ければ line_webhook::relay_http
	line_webhook::RelayFn send;
	//お知らせへの応答を LINE へ push する。無い構成では push しない (line_push は nullopt)
	line_webhook::NoticePusher line_push;
	std::size_t ledger_capacity = kDefaultLedgerCapacity;
};

class RelayService {
public:
	explicit RelayService(ServiceDeps deps);
	//設定を読み直す (読めなければ無し)
	std::vector<Target> targets() const;
	//relay と振り分けた発言を転送し、投稿すべき返事か失敗の種別を返す
	ChatResult forward(const ChatMessage& message, const Route& route);
	//relay と振り分けたお知らせを転送し、返事と LINE への push の結果か失敗の種別を返す
	NoticeResult forward_notice(const NoticeMessage& message, const Route& route);

private:
	struct Posted {
		ResultKind kind = ResultKind::failed;
		Failure failure = Failure::connect;
		std::optional<int> status;
		std::string body;
	};
	Posted post(const std::string& message_id, const Target& target, const lapilli::Json& payload);

	ServiceDeps deps_;
	MessageLedger ledger_;
};

} // namespace concordia::chat_relay
