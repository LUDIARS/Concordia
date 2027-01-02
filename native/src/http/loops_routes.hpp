// Domain: http-interface
// ワークフローのループを見る口と画面 (計画の決定 89、spec/feature/workflow-loops.md 第 5 章)。元の台帳は読むだけ。
// 観測の停止・再開・1 回進行だけは制御口でできる (項目11)。
//   GET /loops                          画面 (HTML だけ。中身は下の口から読む)
//   GET /v1/loops?view=&workflow=       一覧。view は items (1 件ずつ) か counts (件数だけ)。省くと、見てよい方
//   GET /v1/loops/:workflow/:key        1 件の、前の周と段の移り
//   GET|POST /v1/loops/control          観測の状態 / {action: pause|resume|advance}。管理者か公開側でない loopback だけ
// items と 1 件は、管理者 (公開ホストの owner / admin か管理トークン) と、公開側でない loopback だけ。ほかの人には件数と、
// 本人が持ち主の拠点のオートループだけ。旗 CONCORDIA_LOOPS=0 (または DB 無し) なら、画面は無い道、口は 503。
// Thread-safety: 状態を持たない (渡された関数が守る)。
#pragma once
#include "http/access.hpp"
#include "loops/view.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace concordia::http {

struct LoopRouteDeps {
	std::function<loops::Snapshot()> snapshot;	//無ければ旗が切
	std::function<loops::RunHistory(const loops::Workflow& workflow, const loops::Item& item)> history;
	std::function<lapilli::json::Json(const std::string& action)> control;	//観測の制御。無ければ制御口は 503
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::int64_t()> now_ms;
};

std::optional<lapilli::http::ServerResponse> handle_loops(const LoopRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
