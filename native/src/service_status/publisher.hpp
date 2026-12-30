// Domain: service-status
// @spec 子会社別のサービス稼働チャンネル
// サービスの稼働の表を 1 つのチャンネルの投稿として持ち続ける (TS 版 src/service-status/publisher.ts の StatusPublisher)。
//   - 自分の投稿 (pages) は書き換えるだけで、通知を鳴らす新しい投稿は増やさない
//   - 送ったが応答が失われた投稿は、送る前に覚えた nonce で探して台帳へ戻す。見つからなければ手で直すまで止まる
//   - 古い「変化の履歴」の投稿 (history) は観測が読めないときでも消す
//   - 台帳の形が違えば、ID を使う前に invalid_service_status_ledger で止まる (CC-SS-05 CC-SS-06 CC-SS-09)
// 台帳は store の service_status_ledger / service_status_pending に JSON で置く (TS 版と同じキーと形)。
#pragma once
#include "service_status/projection.hpp"

#include <atomic>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>

namespace concordia::service_status {

struct StatusStore {
	std::function<std::optional<std::string>(const std::string& key)> get;
	std::function<void(const std::string& key, const std::string& value)> set;
};

//どれも失敗は例外で知らせる (TS 版の Promise の reject と同じ)
struct StatusChannelPort {
	std::function<std::string(const std::string& content, const std::string& nonce)> send;
	//消えていたら false
	std::function<bool(const std::string& id, const std::string& content)> edit;
	std::function<void(const std::string& id)> remove;
	std::function<std::optional<std::string>(const std::string& nonce)> find_nonce;
};

class StatusPublishError : public std::runtime_error {
public:
	explicit StatusPublishError(const std::string& code) : std::runtime_error(code) {}
};

//Thread-safety: thread-safe (refresh が重なったら、後の方は何もせず戻る)。再入: 呼び返しから refresh を呼んでも何もしない
class StatusPublisher {
public:
	StatusPublisher(StatusStore store, StatusChannelPort channel, std::function<std::string()> new_nonce);
	//同時に 2 本は走らない (走っていれば何もしない)。stopped が true になったら次の書き込みの前で止まる
	void refresh(const std::optional<StatusProjection>& projection, const std::string& scope,
		const std::function<bool()>& stopped = [] { return false; });

private:
	StatusStore store_;
	StatusChannelPort channel_;
	std::function<std::string()> new_nonce_;
	std::atomic<bool> busy_{false};
};

} // namespace concordia::service_status
