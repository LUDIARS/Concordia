// Domain: http-interface
// サービスの稼働の口 (TS 版 src/api/service-status.ts の写し。計画の決定 60、P9)。
//   GET /v1/service-status                              本社の全体表示
//   GET /v1/service-status/subsidiaries/:id/settings    子会社に見せる選び
//   PUT 同上                                             今の観測にある候補だけを選べる
//   GET /v1/service-status/subsidiaries/:id/candidates  選べる拠点と、?site= の拠点のサービス
//   GET /v1/service-status/subsidiaries/:id/status      その子会社に見せる分
// 守りは組織の登録簿の口 (http/org_routes) と同じ: 組織モードだけ、読むのは管理者か公開側でない loopback、書くのは管理トークンと CONCORDIA_ORG_WRITE=1。
#pragma once
#include "http/access.hpp"
#include "org/store.hpp"
#include "service_status/publisher.hpp"
#include "service_status/snapshot.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>

namespace concordia::http {

struct ServiceStatusRouteDeps {
	bool org_mode = false;
	bool write_enabled = false;
	org::Store* store = nullptr;	//子会社が在るかを見る。無ければ 503 org_registry_unavailable
	service_status::StatusStore config;	//本社の discord_config
	std::function<service_status::StatusSnapshot()> read;	//Excubitor の観測 (読めなければ例外)
	std::function<double()> now;
};

//この経路でなければ nullopt。GET は Excubitor を待つことがある
std::optional<lapilli::http::ServerResponse> handle_service_status(const ServiceStatusRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);
//遅い列に回す要求か (Excubitor を読む口)
bool service_status_needs_lane(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
