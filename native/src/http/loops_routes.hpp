// Domain: http-interface
// ワークフローのループを見る口と画面 (計画の決定 89、spec/feature/workflow-loops.md 第 5 章)。読むだけで、止める・進める口は無い。
//   GET /loops                          画面 (HTML だけ。中身は下の口から読む)
//   GET /v1/loops?view=&workflow=       一覧。view は items (1 件ずつ) か counts (件数だけ)。省くと、見てよい方
//   GET /v1/loops/:workflow/:key        1 件の、前の周と段の移り
// items と 1 件は、管理者 (公開ホストの owner / admin か管理トークン) と、公開側でない loopback だけ。ほかの人には件数と、
// 本人が持ち主の拠点のオートループだけ。旗 CONCORDIA_LOOPS が切なら、画面は無い道、読む口は 503。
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
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::int64_t()> now_ms;
};

std::optional<lapilli::http::ServerResponse> handle_loops(const LoopRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
