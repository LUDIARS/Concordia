// Domain: http-interface
// 各自の Nexus が編集ゲートと push の直前の確かめで使う事実を読む口 (計画の決定 88)。拠点のトークンで名乗る。読むだけで、何も書かない。
//   GET /v1/nexus/gate-facts        リポジトリごとのワークフロー、プロジェクトの旗、チームと部署の設定、許可リスト、強いモデルの名前
//   GET /v1/nexus/pr-state?pr=<PR>  その PR が入ったか (merged / unmerged / unknown)
// 通す・止めるは答えない。TS 版の POST /v1/harness/gate と /v1/sessions/:id/push-check の判定は写さない。
// Thread-safety: 状態を持たない (渡された関数が守る)。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "nexus/gate_facts.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct GateFactsRouteDeps {
	federation::SitesRepo* sites = nullptr;	//無ければ 503 nexus_unavailable
	std::function<nexus::GateFactSources()> facts;	//無ければ 503 gate_facts_unavailable (DB が無い)
	std::function<std::optional<std::string>(const nexus::PrReference&)> pr_status;	//正本の状態の語。読めない・無いは nullopt
	std::function<void(const std::string&)> log;	//読めないときの記録 (中身は渡さない)
};

std::optional<lapilli::http::ServerResponse> handle_gate_facts(const GateFactsRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
