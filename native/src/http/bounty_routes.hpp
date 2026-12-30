// Domain: http-interface
// バグバウンティの口 (TS 版 src/api/bounty{,-actions,-admin,-events,-public}.ts。計画の決定 64、P9)。
//   POST /v1/bounty/reports・/reports/:id/{amend,withdraw,appeal}・/reporters/public-name  報告する側。セッションは同じ機械からだけ、人の代わりは Cocoiru の鍵を持つ経路だけ
//   GET  /v1/bounty/reports・/reports/:id・/events  管理の画面 (読む)
//   GET  /v1/bounty/public-reports・/v1/projects/public-issues  公開してよい物だけ
//   /v1/admin/bounty/…  判定の変更・再審の決定・タスクの作り直し・閉じる・Cocoiru の鍵・企画 (管理トークン)
// 書くのは CONCORDIA_BOUNTY=1 のときだけ。TS 版の Bot だけが呼んだ /reports/:id/close と、起動したセッションだけが呼んだ
// /reports/:id/triage-result は無い (C++ 版は同じプログラムの中で行う)。
#pragma once
#include "bounty/flow.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

struct BountyRouteDeps {
	bounty::Bounty* bounty = nullptr;	//DB が無ければ 503
	bool write_enabled = false;
	std::function<std::vector<bounty::Project>()> public_projects;	//パブリックイシューに出してよい物
	std::function<std::int64_t()> hotfix_daily_limit;
	//Cocoiru の経路の鍵。置けない (暗号の鍵が無い) なら set が投げる
	std::function<std::optional<std::string>()> cocoiru_key;
	std::function<void(const std::optional<std::string>& key)> set_cocoiru_key;
};
//外を待つ書き込み (作業の列で答える)
bool bounty_routes_need_lane(const lapilli::http::ServerRequest& request);
std::optional<lapilli::http::ServerResponse> handle_bounty(const BountyRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
