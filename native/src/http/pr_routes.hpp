// Domain: http-interface
// /v1/prs と /v1/admin/revisor/config の読み口 (TS 版 src/api/prs.ts の GET と src/api/revisor-admin.ts の GET の写し)。
//   GET /v1/prs                      PR のキュー ({ generated_at, counts, grouped, queue })。repo / author で絞る (数は絞った後で数え直す)
//   GET /v1/prs/digest               キューの Markdown ({ markdown })
//   GET /v1/prs/list                 pr_records の行 ({ items })。state (カンマ区切り、知らない値は捨てる)・repo・author・limit
//   GET /v1/prs/revisor              Revisor の local PR ({ configured, base_url, pull_requests, error, error_reason })。
//                                    Revisor が落ちていても 200 で error に理由を入れる
//   GET /v1/prs/revisor/digest       local PR の Markdown ({ markdown, open_count, error })。repository は owner/repo だけ (違えば 400)
//   GET /v1/admin/revisor/config     workflow token の状態 ({ workflow_token_set, source })。値は返さない
// TS 版と同じく入口 (公開側の Cernere SSO) を通った人なら誰でも読める。local PR のマージ・取り下げ・直指定の提出は
// http/revisor_write_routes が先に答える (P7e)。token の保存は写さないので 405 で断る。DB が無ければ 503。Revisor を読む口は作業の列で答える (main.cpp)。
#pragma once
#include "http/access.hpp"
#include "pr/records.hpp"
#include "pr/revisor.hpp"
#include "shared/secret_box.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <optional>

namespace concordia::http {

struct PrRouteDeps {
	pr::PrRecordsRepository* repo = nullptr;	//無ければ (DB なし) キューの口は 503
	std::optional<pr::RevisorLocalPrReader> revisor;	//無ければ Revisor を使わない構成 (configured: false)
	pr::RevisorConfigRepository* revisor_config = nullptr;
	const shared::SecretBox* secret_box = nullptr;	//鍵が無ければ nullptr
	std::function<std::int64_t()> now_sec;
	std::function<void(const std::string&)> warn;
};

//path が /v1/prs(/...) か /v1/admin/revisor(/...) なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_prs(const PrRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

//作業の列で答える口 (Revisor・Excubitor を読む)
bool pr_route_needs_lane(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
