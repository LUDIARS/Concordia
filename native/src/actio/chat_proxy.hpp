// Domain: taskflow
// Actio のチャット連携の中継 (TS 版 src/platform/actio-chat-*.ts。CC-ACTIO-CHAT-01/02。計画の決定 61、P9)。
// Actio はチームの Discord・Slack の Bot の鍵を持たず、Cc が決めた操作だけを、そのチームの会社の Bot で行う。
//   - 通すのは決めた道だけ。Discord のチャンネルと Slack のワークスペースが、頼まれた会社の物かを先に確かめる
//   - 書き込みは送り直さない (Actio が操作を覚えていて、失った応答を突き合わせる)
// 鍵はログにも例外の文言にも出さない。
// Thread-safety: ChatProxy は thread-safe
#pragma once
#include "org/store.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace concordia::actio {

using lapilli::json::Json;

using ChatEnv = std::function<std::optional<std::string>(const char* name)>;

//共有秘密。ACTIO_CHAT_SHARED_SECRET (空なら切) か EXCUBITOR_SERVICE_CONFIG_JSON の actioChatSharedSecret。形が違えば例外 (値は文言に出さない)
std::string read_chat_secret(const ChatEnv& env);

//管理者が決めた、チームの所属と違う会社の Discord への宛先
struct ChatDestination {
	std::string team_id;
	std::string subsidiary_id;
	std::string workspace_id;
	bool headquarters_credential = false;
};
//CONCORDIA_ACTIO_CHAT_DESTINATIONS か EXCUBITOR_SERVICE_CONFIG_JSON の actioChatDestinations。形が違えば例外
std::vector<ChatDestination> read_chat_destinations(const ChatEnv& env);

struct ChatRequest {
	std::string team_id;
	std::string platform;	//discord / slack
	std::string workspace_id;
	std::string path;
	std::string method;
	std::optional<Json> body;
};
bool is_allowed_chat_request(const ChatRequest& request);

struct ChatCredentials {
	std::string token;
	std::optional<std::string> workspace_id;	//Discord のサーバー (Slack は鍵から確かめる)
};

//本社の接続。使うときに読む (設定の変更をすぐ反映する)
struct HeadquartersChat {
	std::optional<std::string> discord_token;	//有効でなくても、設定した鍵
	bool discord_enabled = false;
	std::optional<std::string> discord_guild;
	std::optional<std::string> slack_token;	//有効なときだけ
};
//チームの会社に合う鍵。使えなければ nullopt
std::optional<ChatCredentials> chat_credentials(org::Store& store, const std::vector<ChatDestination>& destinations, const HeadquartersChat& headquarters,
	const std::function<std::optional<std::string>(const std::string& encrypted)>& decrypt, const ChatRequest& request);

//確かめた所属 (チャンネル → サーバー、鍵 → ワークスペース) を 10 分だけ覚える。鍵そのものは残さない
class ChatScopeCache {
public:
	explicit ChatScopeCache(std::function<std::int64_t()> now_ms, std::size_t max_entries = 500) : now_ms_(std::move(now_ms)), max_entries_(max_entries) {}
	std::optional<std::string> get(const std::string& platform, const std::string& token, const std::string& subject);
	void set(const std::string& platform, const std::string& token, const std::string& subject, const std::string& scope);

private:
	struct Entry {
		std::string key;
		std::string scope;
		std::int64_t expires_at = 0;
	};
	std::mutex mutex_;
	std::function<std::int64_t()> now_ms_;
	std::size_t max_entries_;
	std::list<Entry> entries_;	//入れた順
	std::unordered_map<std::string, std::list<Entry>::iterator> index_;
};

struct ChatAnswer {
	int status = 200;
	std::string body;	//JSON
	std::optional<std::string> retry_after;
};

class ChatProxy {
public:
	using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
	struct Deps {
		std::function<std::optional<ChatCredentials>(const ChatRequest&)> credentials;
		Fetch fetch;
		std::function<std::int64_t()> now_ms;
	};
	explicit ChatProxy(Deps deps) : deps_(std::move(deps)), scopes_(deps_.now_ms) {}

	//届かなければ投げる
	ChatAnswer request(const ChatRequest& request);

private:
	//頼まれた会社の物なら nullopt、違えば断る応答
	std::optional<ChatAnswer> check_discord_scope(const ChatRequest& request, const ChatCredentials& credentials, std::int64_t deadline);
	std::optional<ChatAnswer> check_slack_scope(const ChatRequest& request, const ChatCredentials& credentials, std::int64_t deadline);
	lapilli::http::ClientResponse send(const ChatRequest& request, const std::string& token, const std::string& method, const std::string& url, const std::optional<Json>& body,
		std::int64_t deadline);

	Deps deps_;
	ChatScopeCache scopes_;
};

} // namespace concordia::actio
