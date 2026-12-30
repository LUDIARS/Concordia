// Domain: http-interface
// CDGD のマネジメントと自走ループの遮断器の口 (TS 版 src/api/{management,autonomous-loop}.ts。計画の決定 63、P9)。
//   GET|POST|PATCH /v1/admin/management/…    人間の管理面 (任務・依頼・配達)。守りは admin_rejection
//   POST /v1/management/{events,requests/:id/outcome}  変更の受付口と成果の記録。公開側でない loopback だけ
//   GET|POST /v1/management/{context,changes,decisions,requests…,acknowledge}  dots 向け。任務の Bearer トークンが要る
//   GET|POST|PATCH /v1/autonomous-loop/circuit-breaker…  公開側でない loopback だけ
// 書くのは CONCORDIA_MANAGEMENT=1 のときだけ (切なら 503 management_disabled)
#pragma once
#include "http/access.hpp"
#include "management/service.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

struct ManagementRouteDeps {
	management::Service* service = nullptr;	//DB が無ければ 503
	bool write_enabled = false;
};
std::optional<lapilli::http::ServerResponse> handle_management(const ManagementRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

//dots の認証の失敗を数える守り (専用の入口だけが渡す)
struct DotsGuard {
	std::function<bool()> limited;
	std::function<void()> failed;
};
//dots 向けの 7 操作。parts は /v1/management の下の道。どれでもなければ nullopt
std::optional<lapilli::http::ServerResponse> handle_dots(management::Service& service, const lapilli::http::ServerRequest& request, const std::vector<std::string>& parts,
	const DotsGuard& guard = {});

} // namespace concordia::http
