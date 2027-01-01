// Domain: http-interface
// 管理の口 (/v1/admin/...) の守りと、書く側の旗の確認を 1 か所にまとめたもの (計画の決定 32・52)。
//   読む: 管理者か、公開側でない loopback
//   書く: 管理トークン (x-concordia-admin-token) が一致したときだけ。TS 版は多くの口を入口の境界だけで守っていた (C++ 版の方が厳しい)
#pragma once
#include "http/access.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::http {

inline bool is_read(const lapilli::http::ServerRequest& request) { return request.method == "GET" || request.method == "HEAD"; }

//断るときの応答。通すなら nullopt
std::optional<lapilli::http::ServerResponse> admin_rejection(const lapilli::http::ServerRequest& request, const RequestContext& context);

//読む側の守りだけ (管理者か公開側でない loopback、または操作の一覧を通ったクライアントの鍵)。手元の道具が投げる口にも使う
std::optional<lapilli::http::ServerResponse> viewer_rejection(const lapilli::http::ServerRequest& request, const RequestContext& context);

//人の判断が要る操作の守り。管理トークンが一致したときだけ通し、だれの操作かは本文でなくその証明から決める
struct HumanProof {
	std::optional<lapilli::http::ServerResponse> rejection;	//断るときの応答。通すなら nullopt
	std::string principal;	//SSO の人ならその ID、トークンだけなら admin-token
};
HumanProof human_proof(const RequestContext& context);

//Cernere でログインした組織の管理者 (役割は入口が確かめた後) が、Cc の画面から押したか。Cookie だけで動くので、同じオリジンの画面からの送信だけを、その人の操作とする。
//管理トークン・loopback・道具の鍵・AI は通さない。通すなら利用者の番号
std::expected<std::string, lapilli::http::ServerResponse> person_on_screen(const lapilli::http::ServerRequest& request, const RequestContext& context);

//この機械の中のサービスからの直の要求か (ブラウザ・中継・トンネルを通った物は違う)
bool is_local_service(const lapilli::http::ServerRequest& request);

lapilli::http::ServerResponse json_response(int status, const lapilli::Json& body);
//{"error": <message>}
lapilli::http::ServerResponse error_response(int status, std::string_view message);
//設定で切られたワークフローの 409 (TS 版 workflow/api-gate の本文)。label は設定の画面の名前
lapilli::http::ServerResponse workflow_disabled_response(const std::string& key, const std::string& label);

//prefix の下の道 (prefix 自身は "")。下でなければ nullopt
std::optional<std::string> path_below(std::string_view path, std::string_view prefix);
//"/" で分けて百分率の符号を戻す (戻せない部分はそのまま)。"" は空の一覧
std::vector<std::string> path_segments(std::string_view rest);

} // namespace concordia::http
