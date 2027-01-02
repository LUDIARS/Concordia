// Domain: http-interface
// 要求ごとの「誰が見ているか」と入口の判定 (P5)。
//  - 公開ホスト (CONCORDIA_WEB_PUBLIC_HOST) を有効にしていれば、公開側の要求は Cernere の SSO で判定する
//    (web_sso/gate。TS 版と同じ文言・status・Cookie)。通った人は Cernere の利用者 ID と組織ロールで見る。
//  - 公開側でない要求 (loopback / Tailscale) は今の境界のまま通し、管理トークン (x-concordia-admin-token) が
//    一致したときだけ管理者として見る。それ以外は誰でもない人 (owner 付きの要件は見えない)。
// 公開側の判定は Cernere に問い合わせて待つので、HTTP の I/O の糸からは呼ばない (needs_lane が true の要求は作業の列へ)。
#pragma once
#include "hub/hub_board.hpp"
#include "web_sso/admin_actor.hpp"
#include "web_sso/config.hpp"
#include "web_sso/session.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

inline constexpr const char* kAssistantName = "cc-ai";	//Cc の AI が書いた物の記録に残す名前

//Cc の AI (Nexus のセッション) が、話している本人の代わりに動かす要求の印 (http/interface_routes の pass_assistant だけが付ける)。
//操作の一覧の read と write だけが通っている。管理者の印・管理トークン・loopback の信用は持たず、ここには本人が読める範囲だけを写す
struct AssistantActor {
	bool reads_pages = false;	//本人が、管理者か手元の loopback だけに見せる口を読めるか
};

struct RequestContext {
	hub::Viewer viewer;
	//公開側から来た要求 (公開ホスト宛て、またはトンネル由来のヘッダー付き)
	bool public_side = false;
	//管理トークンの照合の結果 (管理の更新の口が使う。公開側でもローカルでも同じに照合する)
	web_sso::AdminActor admin_actor = web_sso::AdminActor::NotConfigured;
	//公開ホストの Cernere SSO を通った人 (TS 版の c.get("concordiaWebIdentity")。確認チェックシートの actor に使う)
	std::optional<web_sso::EnterpriseSession> web_identity;
	//クライアントの鍵 (http/interface_routes) で来た要求の鍵の ID。操作の一覧にある物だけが通っている
	std::optional<std::string> client;
	std::string client_name;	//その鍵に付けた名前 (管理者が付ける)
	std::vector<std::string> client_grants;	//その鍵か画面に許した範囲 ("cards:read")。ほかの口の中身をまとめて出す口が、元の口の許可も確かめる
	std::optional<AssistantActor> assistant;
};

struct AccessResult {
	//断るときの応答 (no-store と、要るなら Cookie の消去付き)
	std::optional<lapilli::http::ServerResponse> denied;
	RequestContext context;
	//通すときに応答へ足す Set-Cookie
	std::optional<std::string> set_cookie;
};

struct AccessOptions {
	std::optional<web_sso::WebSsoConfig> sso;
	//公開側の判定に使う Cernere の口 (sso があるときは必須)
	web_sso::SessionClient* client = nullptr;
	std::optional<std::string> admin_token;
	//秒 (UNIX 時刻)。空なら今の時刻
	std::function<std::int64_t()> now;
	//追加の保護設定と、いま Cr で検証した本人を照合する。既定は表示しない。
	std::function<bool(const web_sso::EnterpriseSession&)> join_view = {};
};

//署名で確かめるので、公開ホストでも SSO を通さない口
inline constexpr std::string_view kGithubWebhookPath = "/v1/github/webhook";

class Access {
public:
	explicit Access(AccessOptions options);
	[[nodiscard]] AccessResult resolve(const lapilli::http::ServerRequest& request, bool allow_login = true) const;
	//管理トークンの見出しだけを見る (通信もセッションの確かめもしない)
	[[nodiscard]] web_sso::AdminActor admin_actor(const lapilli::http::ServerRequest& request) const;
	//Cernere に問い合わせうる要求 (作業の列で答える)
	[[nodiscard]] bool needs_lane(const lapilli::http::ServerRequest& request) const;

private:
	AccessOptions options_;
};

//Routes と Access をつないだ 1 本の答え方 (断り・Set-Cookie を含む)
lapilli::http::ServerResponse answer(const Access& access,
	const std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&, const RequestContext&)>& handle,
	const lapilli::http::ServerRequest& request);

} // namespace concordia::http
