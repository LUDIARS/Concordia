// Domain: line-webhook-relay
// LINE webhook の受け口 `POST /hooks/line/:channel` と、サービスから LINE のトークへ送る口
// `POST /hooks/line/:channel/push/:service` (TS 版 src/line-webhook/route.ts・dispatch.ts・push-route.ts・http.ts の写し。
// spec/feature/line-webhook-relay.md §受け口・§転送・§サービスの応答と LINE への返信・§LINE push の受け口)。
// Cc の認証 (公開ホストの SSO) を通さない唯一の経路なので、main はこの経路を Access (SSO) より前で振り分ける (LINE-WH-INV-01)。
// 署名はチャネルシークレットでここで検証し、イベントを「グループ + 言葉」でサービスへ振り分けて中継トークン付きで並行に渡す。
// LINE への返信も Cc が行い、LINE への応答を返した後に送る (HubResult::after)。
// 応答はすべて cache-control: no-store。ログにはチャネル・サービス名・status・所要時間・本文バイト数・件数だけを出し、
// 秘密値・本文・署名・replyToken・メッセージ・宛先 ID・requestId は出さない (LINE-WH-INV-04)。
#pragma once
#include "line_webhook/line_api.hpp"
#include "line_webhook/push.hpp"
#include "line_webhook/relay.hpp"
#include "line_webhook/secrets.hpp"
#include "line_webhook/talk_links.hpp"
#include "line_webhook/targets.hpp"

#include <lapilli/http/server.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::line_webhook {

inline constexpr std::string_view kHookPathPrefix = "/hooks/line";
inline constexpr std::size_t kMaxWebhookBodyBytes = 1024 * 1024;

//"/hooks/line" か "/hooks/line/..." (この口が答える経路。SSO を通さない)
bool is_line_hook_path(std::string_view path);

struct HubDeps {
	//サービスの登録。要求ごとに読む (設定の変更を再起動なしで効かせる)
	std::function<std::vector<Target>()> targets;
	//チャネルの秘密値を要求ごとに読む。無ければすべて未設定 (受け口は 503)
	std::function<ChannelSecrets(const std::string& channel)> secrets;
	//サービスの中継トークン。無いサービスへは送らない (その回し先は失敗)
	std::function<std::optional<std::string>(const std::string& service)> relay_token;
	//トークごとの紐付け (必須)
	TalkLinkStore* talk_links = nullptr;
	//転送。既定は relay_http
	RelayFn relay;
	//LINE reply API。既定は make_reply_sender()
	ReplySender send_reply;
	//push トークンの SHA-256 (hex)。未発行なら nullopt (503)
	std::function<std::optional<std::string>(const std::string& service)> push_token_hash;
	//pushEnabled。既定は無効 (403)
	std::function<bool(const std::string& service)> push_enabled;
	//LINE push API。既定は make_push_sender()
	PushSender send_push;
	//送信上限と requestId の記憶。無ければ受け口が 1 つ持つ
	std::shared_ptr<PushLedger> ledger;
	//1 行のログ (秘密値・本文を含めない)
	std::function<void(const std::string& line)> log;
	//ミリ秒 (紐付けの時刻・push の上限)
	std::function<std::int64_t()> now;
	std::chrono::milliseconds relay_timeout = kRelayTimeout;
};

struct HubResult {
	lapilli::http::ServerResponse response;
	//応答を返した後に行うこと (LINE への返信)。無ければ空
	std::function<void()> after;
};

class LineHub {
public:
	explicit LineHub(HubDeps deps);
	//is_line_hook_path の要求に答える。I/O の糸では呼ばない (転送で最大 5 秒待つ)
	HubResult handle(const lapilli::http::ServerRequest& request) const;

private:
	HubResult webhook(const lapilli::http::ServerRequest& request) const;
	lapilli::http::ServerResponse push(const lapilli::http::ServerRequest& request, const std::string& channel, const std::string& service) const;
	HubDeps deps_;
};

//n 個の仕事を最大 max_threads 本の糸で並行に回す (1 個なら呼び出した糸で)。fn は投げないこと
void run_parallel(std::size_t n, std::size_t max_threads, const std::function<void(std::size_t index)>& fn);

} // namespace concordia::line_webhook
