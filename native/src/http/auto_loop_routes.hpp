// Domain: http-interface
// オートループの設定と状況の口 (TS 版 src/api/auto-loop.ts。計画の決定 82、spec/feature/auto-loop-cc.md)。
//   GET /v1/admin/auto-loop                    切り替え・件数・枠・渡せない理由。管理者か公開側でない loopback。旗が切でも読める
//   PUT /v1/admin/auto-loop/mode/stampede      {"enabled"}
//   PUT /v1/admin/auto-loop/categories/toggle  {"enabled","label"}
//   PUT /v1/admin/auto-loop/:code              {"enabled"}
//   POST /v1/control/cards/:id/answer          判断カード (auto-loop:) への答え {"answer"}。管理トークンか、カードの持ち主。ほかのカードは次の口へ
// 書く口は管理トークンと CONCORDIA_AUTO_LOOP=1 (切なら 503 auto_loop_disabled)。
// Thread-safety: 状態を持たない。
#pragma once
#include "auto_loop/loop.hpp"
#include "auto_loop/status.hpp"
#include "http/access.hpp"
#include "projects/registry.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>

namespace concordia::http {

struct AutoLoopRouteDeps {
	bool enabled = false;
	auto_loop::Store* store = nullptr;	//無ければ 503
	auto_loop::Status* status = nullptr;
	auto_loop::Loop* loop = nullptr;	//旗が切なら無い
	const projects::ProjectCodesRepository* projects = nullptr;
	control_cards::ControlCardRepository* cards = nullptr;
	std::function<void()> answered;	//答えが決まったとき (次の巡回をすぐ回す)
};

std::optional<lapilli::http::ServerResponse> handle_auto_loop(const AutoLoopRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);
std::optional<lapilli::http::ServerResponse> handle_auto_loop_answer(const AutoLoopRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
