// Domain: web-access
// Cernere の project WS (/ws/project) への 1 本の接続。TS 版 src/web-sso/cernere-project-channel.ts と同じ動き。
//  - project token は POST {cernere}/api/auth/login (grant_type: project_credentials) で取り、期限の 60 秒前まで使い回す
//    (Cernere 側の発行上限が 10 回 / 300 秒なので、要求ごとに取り直さない)。
//  - 要求は module_request に request_id を付けて送り、module_response / error を同じ id で受ける。ping には pong を返す。
//  - 1 要求の待ちは 10 秒。待ちの切れ・切断・届かないは CernereUnavailable、Cernere の error は CernereRejected。
//    error でも、時間を置けば通りうるもの (error.retryable、企業セッションの障害) は CernereUnavailable。
// 接続は自前の I/O の糸 1 本で持ち、request() は呼んだ糸を止めて待つ (HTTP の I/O の糸から呼ばない)。
#pragma once
#include "web_sso/session.hpp"

#include <lapilli/http/client.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::web_sso {

struct ProjectChannelOptions {
	std::string cernere_url;
	std::string client_id;
	std::string client_secret;
	std::chrono::milliseconds timeout{10000};
	//project token を取る HTTP (テストでは偽物を渡す)。既定は lapilli::http::try_fetch
	std::function<std::optional<lapilli::http::ClientResponse>(const lapilli::http::ClientRequest&)> fetch;
	// Dedicated operator socket. Reject a new generation, even on the same peer key.
	bool operator_connection = false;
};

class CernereProjectChannel final : public ModuleChannel {
public:
	explicit CernereProjectChannel(ProjectChannelOptions options);
	~CernereProjectChannel() override;
	CernereProjectChannel(const CernereProjectChannel&) = delete;
	CernereProjectChannel& operator=(const CernereProjectChannel&) = delete;

	lapilli::Json request(const std::string& module, const std::string& action, const lapilli::Json& payload) override;
	//以後の要求はすべて CernereUnavailable。待っている要求も同じで終える
	void close();

	struct Impl;

private:
	std::unique_ptr<Impl> impl_;
};

//ws(s)://<host>/ws/project?token=<token> (TS 版の new URL("/ws/project", cernereUrl) と同じく base の path は使わない)
std::optional<std::string> project_socket_url(const std::string& cernere_url, const std::string& token);

} // namespace concordia::web_sso
