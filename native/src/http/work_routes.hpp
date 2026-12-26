// Domain: http-interface
// 作業の一覧の口 (計画の決定 71)。
//   POST /v1/nexus/work                 Nexus が送る (拠点のトークンで名乗る。CONCORDIA_NEXUS_WORK=1 のときだけ。切なら 503 nexus_work_disabled)
//   GET  /v1/nexus/work?scope=mine|org  自分の作業 (既定) か、組織全体のプロジェクトごとの件数
//   GET  /v1/work/repos                 画面が読む。形は TS 版 (src/api/work.ts) と同じ
// 見せる範囲は nexus/work_view。/v1/work/conversations は会話を集めないので理由付き 404 のまま。
// Thread-safety: 状態を持たない (WorkStore が守る)。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "nexus/work_view.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

struct WorkRouteDeps {
	federation::SitesRepo* sites = nullptr;	//無ければ受ける口は 503 nexus_unavailable
	nexus::WorkViewDeps view;	//store が無ければ 503 nexus_work_unavailable (DB が無い)
	bool enabled = false;	//CONCORDIA_NEXUS_WORK=1
};

std::optional<lapilli::http::ServerResponse> handle_work(const WorkRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
