// Domain: http-interface
// 公開の道でつなぐワーカーに、拠点を任せる口 (spec/feature/worker-gate.md 第 3 章)。人が使う。ワーカー自身は、ここではなく専用の口 (worker_gate/gate.hpp) を使う。
//   GET  /v1/admin/worker-nodes                    一覧。つなぎ先の案内 (秘密は入っていない) も付く。管理者か公開側でない loopback
//   POST /v1/admin/worker-nodes/:name/assign       {sites} 任せる拠点を決める。人の証明 (管理トークン)
//   POST /v1/admin/worker-nodes/:name/unassign     外す。人の証明
// 鍵の登録と失効は、ここには無い。Cernere で行う。
// CONCORDIA_WORKER_GATE_URL が無ければ、どれも 503 worker_gate_disabled。
// Thread-safety: 状態を持たない (渡す関数の側が守る)。
#pragma once
#include "http/access.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <set>
#include <string>

namespace concordia::http {

struct WorkerNodeRouteDeps {
	std::function<lapilli::Json()> list;	//無ければ 503
	std::function<std::string(const std::string& worker, const std::set<std::string>& sites, const std::string& by)> assign;	//できなければ理由
	std::function<bool(const std::string& worker)> unassign;	//任せていなければ false
};

std::optional<lapilli::http::ServerResponse> handle_worker_nodes(const WorkerNodeRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
