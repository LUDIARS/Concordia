// Domain: http-interface
// Revisor の書く側・Revisor の知らせ・チェックアウトの錠・サービスの版の口 (P7e)。TS 版の次の写し:
//   POST /v1/prs/local/:id/merge     src/api/prs.ts (マージ。要求者は下の通り)
//   POST /v1/prs/local/:id/close     src/api/prs.ts (取り下げ)
//   POST /v1/prs/local/direct        src/api/prs.ts (repo_path とブランチの直指定の提出)
//   POST /v1/prs/local               セッションの提出。C++ 版はセッションを持たないので TS 版の口が無い構成と同じ 503
//   POST /v1/prs/local/:id/fast-lane 同じく 503 (local_pr_fast_lane_unavailable)
//   GET  /v1/checkouts/lock          src/api/checkouts.ts (C5。セッションは持たないので試験の占有だけを見る)
//   GET  /v1/service-versions        src/api/service-versions.ts
//   POST /v1/revisor/notices         C++ 版で足した Revisor の知らせの受け口 (C4、決定 41)。Hub の鍵 x-hub-token ("revisor") で確かめ、
//                                    本文 {text, ts?} を Gen5 の送り手の on_revisor_notice に渡す。checkout_published は on_checkout_published へ (P7g の deploy)
// マージと取り下げの要求者 (TS 版は「セッションの直近の人間の指示者」と名簿で決める。C++ 版は HTTP の文脈で決める):
//   - 管理トークン (x-concordia-admin-token) が一致 → admin-token
//   - 公開側の Cernere SSO を通った持ち主 (solo は持ち主の利用者、org は管理の役割) → web:<org>:<user>。同じオリジンの画面からだけ
//   - それ以外 (loopback でトークン無しを含む) → 403 merge_authorizer_unknown / close_authorizer_unknown
//     (手元の LLM のセッションが自分の PR をマージしないように、loopback だけでは通さない)
#pragma once
#include "checkouts/lock.hpp"
#include "config/mode.hpp"
#include "http/access.hpp"
#include "pr/merge.hpp"
#include "pr/submission.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct RevisorWriteRouteDeps {
	config::ModeDecision mode;
	//マージと取り下げ (Revisor と project code の登録簿)。無ければ 503
	std::optional<pr::LocalPrActionDeps> actions;
	//直指定の提出。無ければ 503
	std::function<pr::LocalPrSubmissionResult(const pr::DirectLocalPrRequest&)> submit_direct;
	//Revisor の知らせの鍵 (hub config の "revisor" の tokenEnv)。無ければ知らせは受けない (401)
	std::optional<std::string> notice_token;
	//知らせの本文 (Gen5 の送り手)。無ければ読んで残すだけ
	std::function<void(const std::string& text, std::int64_t ts)> on_notice;
	//知らせがマージの終局だったとき (Conflux のマージの巡回を前倒しする)
	std::function<void()> on_merged_notice;
	//知らせが checkout の公開だったとき (本文をそのまま渡す。P7g の deploy。重複の抑止は受け手が持つ)
	std::function<void(const std::string& text)> on_checkout_published;
	//チェックアウトの錠。claims が空なら 503 (claims_unavailable)
	checkouts::CheckoutLockDeps lock;
	//サービスの版。projects.list が空なら口は 503 (project code の登録簿が無い)
	std::optional<checkouts::ServiceVersionsDeps> versions;
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
};

//path が上の口なら答える。それ以外は nullopt (GET の /v1/prs は pr_routes が答える)
std::optional<lapilli::http::ServerResponse> handle_revisor_write(const RevisorWriteRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

//作業の列で答える口 (Revisor・git・DB を待つ)
bool revisor_write_needs_lane(const lapilli::http::ServerRequest& request);

//マージと取り下げの要求者 (上の説明)。決まらなければ nullopt
std::optional<pr::LocalPrRequester> local_pr_requester(const config::ModeDecision& mode, const RequestContext& context);

//TS 版 inspectImplementationRepo (git の top と origin。失敗は "implementation bind: repository/<理由>")
checkouts::RepoContext inspect_implementation_repo(const std::string& cwd);

//本文のいちばん上の行が Revisor のマージの終局か
bool is_merged_notice(const std::string& text);

} // namespace concordia::http
