// Domain: line-webhook-relay
// サービスから LINE のトークへ送る口の判定 (TS 版 src/line-webhook/push-request.ts・push-token.ts (照合)・
// push-recipients.ts・push-retry-key.ts・push-limits.ts の写し。spec/feature/line-webhook-relay.md §LINE push の受け口)。
//  - 本文は {"requestId","messages":[{"text"}]} だけ (text だけ・1〜3 件・各 1〜1000 字、未知のキーは形違い)
//  - push トークンは中継トークンとは別物で、Cc はその SHA-256 (hex) だけを持ち、定数時間で照合する
//  - 送り先はそのチャネルでそのサービスを「ふだんの相手」にしているトーク (呼びかけの言葉だけのトークへは送らない)
//  - X-Line-Retry-Key は (channel, service, requestId, トーク) から決まる UUID の形
//  - 1 サービスあたり 1 分 10 件。requestId は (channel, service) ごとに 24 時間覚え、同じ requestId には前回の結果を返す
//    (送信中の同じ requestId は同じ送信を待つ)。どちらもプロセス内のメモリ (再起動で忘れても LINE 側の Retry-Key で二重送信にならない)
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::line_webhook {

inline constexpr std::size_t kMaxPushMessages = 3;
inline constexpr std::size_t kMaxPushTextLength = 1000;
inline constexpr std::size_t kMaxPushBodyBytes = 64 * 1024;
inline constexpr std::size_t kPushRateLimit = 10;
inline constexpr std::int64_t kPushRateWindowMs = 60'000;
inline constexpr std::int64_t kPushRequestMemoMs = 24LL * 60 * 60 * 1000;

struct PushBody {
	std::string request_id;
	std::vector<std::string> texts;
	bool operator==(const PushBody&) const = default;
};

//本文が取り決めの形のときだけ requestId と本文の一覧を返す (line-wh-C-14)。body は JSON.parse の結果 (読めなければ null)
std::optional<PushBody> parse_push_request(const lapilli::Json& body);

//SHA-256 の hex
std::string hash_push_token(std::string_view token);
//`Authorization: Bearer <トークン>` のトークンが保存したハッシュと一致するときだけ true (定数時間) (line-wh-C-15)
bool match_push_token(const std::optional<std::string>& stored_hash, const std::optional<std::string>& authorization);

struct PushTalkRow {
	std::string channel;
	std::string talk_id;
	std::string service;
	bool is_default = false;
};

//そのチャネルでそのサービスがふだんの相手のトークだけを重複なく返す (line-wh-C-16)
std::vector<std::string> select_push_talks(const std::vector<PushTalkRow>& links, std::string_view channel, std::string_view service);

//UUID の形で、同じ 4 つ組からは同じ値 (line-wh-C-17)
std::string derive_push_retry_key(std::string_view channel, std::string_view service, std::string_view request_id, std::string_view talk_id);

struct PushSlot {
	bool allowed = false;
	//直近 1 分の送信時刻 (許可したときは now を含む)
	std::vector<std::int64_t> history;
	bool operator==(const PushSlot&) const = default;
};

//直近 1 分の送信が上限未満なら枠を 1 つ取る (line-wh-C-18)
PushSlot take_push_slot(const std::vector<std::int64_t>& history, std::int64_t now);

struct PushResult {
	int sent = 0;
	int failed = 0;
	bool operator==(const PushResult&) const = default;
};

//サービスごとの送信枠と requestId ごとの結果。同じ requestId の同時の要求は同じ送信を待つ。糸をまたいで使える
//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class PushLedger {
public:
	enum class Kind {
		//前回の (または送信中の) 結果を返す
		Replay,
		//チャネルアクセストークン未設定 (503)
		NotConfigured,
		//1 分 10 件を超えた (429)
		RateLimited,
		//新しく送る。結果は fulfil で渡す
		Fresh,
	};
	struct Start {
		Kind kind = Kind::Fresh;
		std::shared_future<PushResult> previous;
		std::shared_ptr<std::promise<PushResult>> promise;
	};

	//判定の順は TS 版と同じ: 同じ requestId の記憶 → チャネルアクセストークン → 送信枠
	Start begin(const std::string& memo_key, const std::string& service, std::int64_t now, bool access_configured);

	//テスト用の個別の口 (TS 版 PushLedger と同じ形)
	std::optional<std::shared_future<PushResult>> recall(const std::string& memo_key, std::int64_t now);
	void remember(const std::string& memo_key, std::int64_t now, std::shared_future<PushResult> result);
	bool take(const std::string& service, std::int64_t now);

private:
	void prune_locked(std::int64_t now);
	struct Memo {
		std::int64_t at = 0;
		std::shared_future<PushResult> result;
	};
	std::mutex mutex_;
	std::map<std::string, std::vector<std::int64_t>> slots_;
	std::map<std::string, Memo> results_;
};

} // namespace concordia::line_webhook
