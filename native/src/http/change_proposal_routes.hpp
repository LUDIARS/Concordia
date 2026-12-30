// Domain: http-interface
// 辞書の更新の提案の口 (計画の決定 71)。組織モードのときだけ。
//   Nexus が使う (拠点のトークンで名乗る)
//     POST /v1/nexus/proposals              提案を送る
//     GET  /v1/nexus/proposals/base?kind=&key=  今の辞書の版 (元の版に書く値)
//     GET  /v1/nexus/proposals/results      まだ受け取っていない採用と却下
//     POST /v1/nexus/proposals/results/ack  受け取った印
//   人が使う
//     GET  /v1/dictionary-proposals?state=&kind=&limit=  一覧 (管理者は全部、拠点の持ち主は自分が出した分)
//     GET  /v1/dictionary-proposals/:id     中身と、今の辞書との差分
//     POST /v1/dictionary-proposals/:id/{accept|reject}  管理トークンと、誰が (actor)
//     GET  /v1/shared-memories[/:key]       採用したメモリ (名乗った人とこの機械の画面)。:key は版の履歴
//     DELETE /v1/shared-memories/:key       本人の取り下げ (管理トークン)。古い版も全部消す
// 書く口は CONCORDIA_NEXUS_PROPOSALS=1 のときだけ (切なら 503 nexus_proposals_disabled)。採用は辞書の旗 CONCORDIA_ORG_WRITE=1 も要る。
// Thread-safety: 状態を持たない (ProposalStore・ProposalReview・org::Store が守る)。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "nexus/proposal_review.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace concordia::http {

struct ChangeProposalRouteDeps {
	federation::SitesRepo* sites = nullptr;	//無ければ Nexus が使う口は 503 nexus_unavailable
	nexus::ProposalStore* store = nullptr;	//無ければ 503 nexus_proposals_unavailable
	nexus::ProposalReview* review = nullptr;	//store と一緒に渡す
	nexus::DictionaryPort* dictionary = nullptr;	//同上
	org::Store* memories = nullptr;	//同上
	bool org_mode = false;
	bool enabled = false;	//CONCORDIA_NEXUS_PROPOSALS=1
	bool dictionary_write_enabled = false;	//CONCORDIA_ORG_WRITE=1
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::int64_t()> now_ms;
	std::function<std::string()> new_id;
};

std::optional<lapilli::http::ServerResponse> handle_change_proposals(const ChangeProposalRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
