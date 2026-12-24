// Domain: line-webhook-relay
// LINE の reply API と push API の呼び出し (TS 版 src/line-webhook/reply-client.ts・push-client.ts の写し。
// spec/feature/line-webhook-relay.md §サービスの応答と LINE への返信・§LINE push の受け口)。
// 受け口からは差し替え可能な関数として渡し、テストでは実 LINE を呼ばない。失敗は投げずに結果で返す。
// 本文 (エラー詳細にメッセージや宛先が混ざることがある) は読み捨てる。再送はしない
// (429 = 月間上限なども失敗として返す)。push は受理済みの X-Line-Retry-Key に LINE が 409 を返すので、409 は送れている扱い。
#pragma once
#include "line_webhook/relay.hpp"
#include "line_webhook/replies.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::line_webhook {

inline constexpr std::string_view kLineApiBase = "https://api.line.me";
inline constexpr std::string_view kLineReplyPath = "/v2/bot/message/reply";
inline constexpr std::string_view kLinePushPath = "/v2/bot/message/push";

struct ApiOutcome {
	bool ok = false;
	//失敗したときの LINE の status。送れなかったときは nullopt
	std::optional<int> status;
};

struct ReplyRequest {
	std::string access_token;
	Reply reply;
};

struct PushRequest {
	std::string access_token;
	std::string to;
	std::vector<std::string> texts;
	std::string retry_key;
};

using ReplySender = std::function<ApiOutcome(const ReplyRequest&)>;
using PushSender = std::function<ApiOutcome(const PushRequest&)>;

//api_base は https://api.line.me (テストでは http://127.0.0.1:<port>)。fetch は差し替え口
ReplySender make_reply_sender(std::string api_base = std::string(kLineApiBase), FetchFn fetch = {});
PushSender make_push_sender(std::string api_base = std::string(kLineApiBase), FetchFn fetch = {});

} // namespace concordia::line_webhook
