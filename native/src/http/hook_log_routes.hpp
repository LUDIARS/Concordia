// Domain: http-interface
// 各自の Nexus から受けたフックの記録の口 (計画の決定 71)。
//   POST /v1/nexus/hooks    Nexus が送る (拠点のトークンで名乗る。CONCORDIA_NEXUS_HOOK_LOG=1 のときだけ。切なら 503 nexus_hook_log_disabled)
//   GET  /v1/harness/audit  画面が読む ?session_id&decision&event&limit。形は TS 版 (src/api/harness-session.ts) と同じ。旗が切でも動く
// 見えるのは管理者 (全部) と拠点の持ち主 (自分の分) だけで、それ以外の人には空。/v1/harness のほかの口は理由付き 404 のまま
// (判定するのは各自の Nexus)。
// Thread-safety: 状態を持たない (HookLogStore が守る)。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "nexus/hook_log.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace concordia::http {

struct HookLogRouteDeps {
	federation::SitesRepo* sites = nullptr;	//無ければ受ける口は 503 nexus_unavailable
	nexus::HookLogStore* store = nullptr;	//無ければ 503 nexus_hook_log_unavailable (DB が無い)
	bool enabled = false;	//CONCORDIA_NEXUS_HOOK_LOG=1
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::int64_t()> now_ms;
};

std::optional<lapilli::http::ServerResponse> handle_hook_log(const HookLogRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
