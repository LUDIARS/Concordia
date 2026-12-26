// Domain: line-webhook-relay
// LINE の署名の検証と、サービスへの転送 (TS 版 src/line-webhook/signature.ts・relay-headers.ts・relay.ts の写し。
// spec/feature/line-webhook-relay.md §署名の検証・§転送)。
// 署名は受けた本文バイト列のチャネルシークレットによる HMAC-SHA256 の base64 (JSON を読み直した値ではない)。
// 転送のヘッダは許可リストの 6 本だけで、受けたヘッダは 1 本も写さない (X-Line-Signature・cf-*・x-forwarded-*・Cookie を漏らさない)。
// 転送は lapilli の HTTP クライアントで送る (Host の上書きが効く)。本文は作り直したバイト列のまま送り、
// 再送・キューイングはしない (LINE 側の再送に任せる)。リダイレクトは追わずに失敗にする。
#pragma once
#include "line_webhook/targets.hpp"

#include <lapilli/http/client.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::line_webhook {

inline constexpr std::chrono::milliseconds kRelayTimeout{5000};
//転送先の応答本文の上限。LINE へ返すだけなので大きな本文は要らない
inline constexpr std::size_t kMaxRelayResponseBytes = 1024 * 1024;

//本文バイト列の HMAC-SHA256 base64 と一致するときだけ true (line-wh-C-4)
bool verify_signature(std::string_view channel_secret, std::string_view body, const std::optional<std::string>& signature);

//転送のヘッダ (小文字の名前)。host は指定があるときだけ (line-wh-C-3)
lapilli::http::Headers build_relay_headers(const Target& service, std::string_view relay_token, std::size_t body_bytes);

struct RelayInput {
	std::string url;
	lapilli::http::Headers headers;
	std::string body;
	std::chrono::milliseconds timeout = kRelayTimeout;
	//Discord のチャット中継は concordia-discord-relay で送る
	std::string user_agent = "concordia-line-relay";
};

struct RelayOutcome {
	//応答があったか (無ければ reason が "timeout" / "connect" / "response_too_large")
	bool responded = false;
	int status = 0;
	std::string body;
	std::string reason;
};

using RelayFn = std::function<RelayOutcome(const RelayInput&)>;
using FetchFn = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

//転送先への POST。接続から応答本文の読み終わりまでを 1 本の期限で切る。fetch は差し替え口 (既定は lapilli::http::fetch)
RelayOutcome relay_http(const RelayInput& input, const FetchFn& fetch = {});

} // namespace concordia::line_webhook
