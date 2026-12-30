// Domain: chat-platforms
// Slack の Web API の最小の送り手 (TS 版は @slack/web-api の WebClient に任せていた。計画の決定 35、P6e)。
//   - chat.postMessage (Hub のチャンネルへの催促の写し)、auth.test (Bot のワークスペースを知る)、
//     apps.connections.open (Socket Mode の URL をもらう。app-level token で呼ぶ)、ファイルの添付 (files.*External)
//   - リダイレクトは追わない (RedirectMode::error)。429 は Retry-After が 5 秒以下なら 1 回だけ待って送り直す
//   - 投稿は mrkdwn・リンクの展開・名前の解決 (link_names) をすべて切り、本文は text::neutralize を通してから渡す
// トークン・Socket Mode の URL (ticket を含む)・本文はログや例外の文言に出さない。error は Slack の返す error の符号だけ。
#pragma once
#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <string>

namespace concordia::slack {

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
using Sleep = std::function<void(std::chrono::milliseconds)>;

struct SlackCallResult {
	bool ok = false;
	int status = 0;	//最後の応答の状態コード (送れなかったら 0)
	std::string error;	//英語の 1 行 ("slack error channel_not_found" など)。トークン・本文は含めない
	std::string code;	//Slack が返した error の符号 (channel_not_found など)。Slack が答えなければ空
	std::optional<lapilli::Json> body;	//ok のときの応答
};

struct SlackIdentity {
	std::string team_id;
	std::string user_id;
};

struct SlackApiConfig {
	std::string api_base;
	std::string bot_token;
	std::string app_token;
	bool loopback = false;	//試験用の口 (Socket Mode の URL に ws://127.0.0.1 を受ける)
	std::chrono::milliseconds connect_timeout{10000};
	std::chrono::milliseconds timeout{15000};
};

class SlackWebApi {
public:
	explicit SlackWebApi(SlackApiConfig config, Fetch fetch = {}, Sleep sleep = {});

	//method は "chat.postMessage" など。body は JSON で送る
	SlackCallResult call(const std::string& method, const lapilli::Json& body, bool app_level = false) const;
	//読む口は JSON を受けないので form で送る (conversations.replies・files.getUploadURLExternal)
	SlackCallResult call_form(const std::string& method, const lapilli::url::QueryList& params) const;
	//1 つのファイルをチャンネル (thread があればそのスレッド) に添える。失敗は ok=false
	SlackCallResult upload_file(const std::string& channel_id, const std::optional<std::string>& thread, const std::string& filename, const std::string& bytes, const std::string& comment) const;
	//text はそのまま送る (呼ぶ側が neutralize を通す)
	SlackCallResult post_message(const std::string& channel_id, const std::string& text) const;
	std::optional<SlackIdentity> auth_test() const;
	//Socket Mode の URL。使えない形 (wss で *.slack.com でない、試験用の口のときの ws://127.0.0.1 でない) なら nullopt
	std::optional<std::string> open_connection(std::string* why = nullptr) const;

	[[nodiscard]] bool loopback() const { return config_.loopback; }

private:
	SlackCallResult send(const std::string& method, bool app_level, std::string content_type, std::string body) const;
	SlackApiConfig config_;
	Fetch fetch_;
	Sleep sleep_;
};

//ファイルの送り先として使えるか (https の slack.com か、loopback のときだけ http://127.0.0.1)
bool usable_upload_url(const std::string& url, bool loopback);
//Socket Mode の URL として使えるか (wss の slack.com か、loopback のときだけ ws://127.0.0.1)
bool usable_socket_url(const std::string& url, bool loopback);

} // namespace concordia::slack
