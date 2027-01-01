// Domain: web-access
// Cernere の企業セッション (module "enterprise") の型と、呼ぶ口。TS 版 src/web-sso/enterprise-session-client.ts と同じ。
// login は Cloudflare Access の JWT を Cernere に渡して検証させる (CC-SSO-INV-02)。Cc 自身は JWT を解かない。
// 失敗は 2 種類: Cernere が拒否した (CernereRejected) と、届かなかった (CernereUnavailable)。
#pragma once
#include <lapilli/json.hpp>

#include <stdexcept>
#include <string>

namespace concordia::web_sso {

class CernereRejected : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};
class CernereUnavailable : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//Cernere が、この Concordia の資格情報 (client_id と秘密) を断った。登録が止められたか、鍵が作り直された
class CernereCredentialsRefused : public CernereUnavailable {
public:
	using CernereUnavailable::CernereUnavailable;
};

struct EnterpriseSession {
	std::string user_id;
	std::string project_key;
	std::string organization_id;
	std::string organization_role;
	//秒 (UNIX 時刻)
	double expires_at = 0;
};

struct LoginResult {
	std::string enterprise_token;
	EnterpriseSession session;
};

//Cernere の project WS への 1 本の口。payload を送り、応答の payload を返す (失敗は上の 2 種類を投げる)
class ModuleChannel {
public:
	virtual ~ModuleChannel() = default;
	virtual lapilli::Json request(const std::string& module, const std::string& action, const lapilli::Json& payload) = 0;
};

//入口の判定が使う口 (テストでは偽物を渡す)
class SessionClient {
public:
	virtual ~SessionClient() = default;
	virtual LoginResult login(const std::string& assertion) = 0;
	virtual EnterpriseSession verify(const std::string& enterprise_token) = 0;
};

class EnterpriseSessionClient final : public SessionClient {
public:
	explicit EnterpriseSessionClient(ModuleChannel& channel) : channel_(channel) {}
	LoginResult login(const std::string& assertion) override;
	EnterpriseSession verify(const std::string& enterprise_token) override;
	void logout(const std::string& enterprise_token);

private:
	ModuleChannel& channel_;
};

//応答の session を読む。欠けていれば CernereRejected
EnterpriseSession parse_session(const lapilli::Json& value);

} // namespace concordia::web_sso
