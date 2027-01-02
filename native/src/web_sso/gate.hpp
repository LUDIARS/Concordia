// Domain: web-access
// 公開ホストの入口判定 (spec/feature/web-sso.md CC-SSO-INV-01〜04)。TS 版 src/web-sso/gate.ts と同じ判定・同じ文言。
//  - 公開側でない要求 (loopback / Tailscale) は今の境界のまま通す (Local)。
//  - 公開側は Cookie の企業セッションを Cernere で verify する。無い・失効なら cf-access-jwt-assertion で
//    Cernere に login させ、新しい token を Cookie に置く。
//  - Cernere が今有効と答え、組織ロールが owner / admin の人だけ通す。
//  - Cernere に届かなければ拒否する (ローカル判定へ戻さない)。
#pragma once
#include "web_sso/policy.hpp"
#include "web_sso/session.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::web_sso {

struct GateDecision {
	enum class Kind { Local, Allow, Deny };
	Kind kind = Kind::Local;
	//Allow のとき
	std::optional<EnterpriseSession> session;
	//Deny のとき (401 / 403 / 503)
	int status = 0;
	std::string reason;
	std::optional<std::string> set_cookie;
};

struct GateOptions {
	std::string public_host;
	std::string project_key;
	SessionClient* client = nullptr;
	//WS の upgrade では Cookie を発行できないので login しない
	bool allow_login = true;
	//秒 (UNIX 時刻)
	std::function<std::int64_t()> now;
};

GateDecision decide_access(const HeaderReader& header, const GateOptions& options);
//自動接続のとき (spec/feature/cernere-link.md)。Cookie のセッションだけを見る。無ければ 401 で、ログインは /auth/cernere/login から
GateDecision decide_linked_access(const HeaderReader& header, std::string_view public_host, SessionClient& client);

} // namespace concordia::web_sso
