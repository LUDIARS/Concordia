// Domain: http-interface
// /v1/federation — 連合の拠点の登録簿の口 (TS 版 src/api/federation.ts のうち管制に残る分)。
//   GET  /v1/federation                     拠点の一覧 (登録・つながっているか)
//   POST /v1/federation/sites               拠点の登録とトークンの発行 (平文のトークンはこの応答だけ)
//   POST /v1/federation/sites/:id/revoke    失効 (つながっていれば切る)
// 担当 guild・Villa PC・担当プロジェクト・設定の再配布・調査・拠点ロール (/site) は Nexus 側の役割、
// 口の設定 (/listener) は C++ 版では env だけなので、どれも置かず 404 を返す (計画の決定 25)。
// 一覧は /v1/federation/tasks と同じく管理者か公開側でない loopback だけ。
// 登録と失効は拠点を台帳につなぐ鍵を配る操作なので、管理トークン (x-concordia-admin-token) が一致したときだけ受ける。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

struct FederationSiteRouteDeps {
	federation::SitesRepo* sites = nullptr;	//無ければ 503 (連合の口を立てていない)
	std::function<std::vector<std::string>()> connected_sites;
	std::function<void(const std::string& site_id)> disconnect_site;
};

//path が /v1/federation か /v1/federation/... (tasks を除く) なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_federation_sites(const FederationSiteRouteDeps& deps,
	const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
