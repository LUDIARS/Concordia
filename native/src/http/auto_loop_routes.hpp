// Domain: http-interface
// オートループの状態の口 (計画の決定 87、spec/feature/auto-loop-cc.md)。ループは各自の Nexus が回し、Cc は状態だけを持つ。
//   POST /v1/nexus/loop                        Nexus が送る状況。受けた印と、Cc では持っていない届け出の ID を返す
//   POST /v1/nexus/loop/claims                 Nexus が作業を始める前の届け出。取ってよいかを返す
//   POST /v1/nexus/loop/results                届け出た作業の終わり方
//   GET  /v1/nexus/loop                        自分の拠点の状況と、持っている作業
//   GET  /v1/admin/auto-loop                   全部の拠点を合わせた状況 (形は TS 版と同じ)。管理者か公開側でない loopback
//   POST /v1/admin/auto-loop/claims/release    結果の分からない作業を人が空ける {"site_id","claim_id"}。管理トークン
// 送る口は拠点のトークンで名乗り、CONCORDIA_NEXUS_LOOP=1 のときだけ受ける (切なら 503 nexus_loop_disabled)。
// スイッチを変える口は無い (Nexus の持ち主の設定ファイルが持つ)。
// Thread-safety: 状態を持たない (Store と AnswerRepository が守る)。
#pragma once
#include "auto_loop/view.hpp"
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "nexus/answers.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct AutoLoopRouteDeps {
	federation::SitesRepo* sites = nullptr;	//無ければ受ける口は 503 nexus_unavailable
	nexus::AnswerRepository* answers = nullptr;	//承認の返事の写し。無ければ、承認済みの作業は受けない
	std::function<bool(const std::string& site_id)> settings_approved;	//その拠点のオートループを、持ち主が認めているか (計画の決定 90)。無ければ、どの作業も渡さない
	auto_loop::ViewDeps view;	//store が無ければ 503 nexus_loop_unavailable (DB が無い)
};

//名乗りを確かめた後の受け。ワーカーが運んだ物 (http/loop_call.hpp) もここを通る
enum class LoopReport { Status, Claim, Results };
lapilli::http::ServerResponse take_loop(const AutoLoopRouteDeps& deps, const std::string& site_id, LoopReport kind, const std::string& body);

std::optional<lapilli::http::ServerResponse> handle_auto_loop(const AutoLoopRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
