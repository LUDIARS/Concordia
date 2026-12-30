// Domain: http-interface
// 各自の Nexus の設定を認める口 (計画の決定 90、spec/feature/nexus-cc-settings.md)。
//   POST /v1/nexus/settings                          Nexus が、いまの設定が許している事の全部を送る (拠点のトークンで名乗る)。認めた分と、待っている変更を返す
//   GET  /v1/nexus/settings                          人が見る。管理者は全部の拠点、持ち主は自分の拠点だけ
//   POST /v1/nexus/settings/:site/{approve|decline}  {"requestId"}。SSO で名乗った、その拠点の持ち主だけ (403 owner_only)。見ていた変更が変わっていれば 409 request_changed と新しい中身
//   POST /v1/nexus/settings/:site/revoke             認めた分を全部取り消す。持ち主 (SSO) か、管理トークン
// 管理者の印・管理トークン・クライアントの鍵・画面の会話の AI・手元の loopback では認められない。
// 旗 CONCORDIA_NEXUS_SETTINGS が切なら、書く口は 503 nexus_settings_disabled。
// Thread-safety: 状態を持たない (SettingsApproval が守る)。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "nexus/settings_approval.hpp"

#include <lapilli/http/server.hpp>

#include <map>
#include <optional>
#include <string>

namespace concordia::http {

struct NexusSettingsRouteDeps {
	federation::SitesRepo* sites = nullptr;	//無ければ受ける口は 503 nexus_unavailable
	nexus::SettingsApproval* approval = nullptr;	//無ければ 503 nexus_settings_unavailable (DB が無い)
	bool enabled = false;	//CONCORDIA_NEXUS_SETTINGS=1
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
};

//名乗りを確かめた後の受け。ワーカーが運んだ物 (http/loop_call.hpp) もここを通る
lapilli::http::ServerResponse take_settings(const NexusSettingsRouteDeps& deps, const std::string& site_id, const std::string& body);

std::optional<lapilli::http::ServerResponse> handle_nexus_settings(const NexusSettingsRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
