// Domain: http-interface
// 離れた所の Revisor の様子と、審査の頼み (spec/feature/review-relay.md)。
//   GET  /v1/admin/service-states        ワーカーが送った状態の写し (state_mirror)。出どころごとに、そろっているか・古くないか・中身
//   GET  /v1/admin/review-orders         審査の頼みの一覧 (開いている物と、閉じた最近の物)
//   GET  /v1/admin/review-orders/:id     1 件
//   POST /v1/admin/review-orders         {worker, kind: submit・review, idempotencyKey, ask} 頼む。人だけ (管理トークンか、組織の管理者のログイン)
// 読むのは、管理者か公開側でない loopback、または操作の一覧を通ったクライアントの鍵。
// 写しを受けていなければ 503 state_not_kept、審査の頼みを開いていなければ 503 review_not_open。
// Thread-safety: 状態を持たない (渡す関数の側が守る)
#pragma once
#include "http/access.hpp"
#include "review_relay/ledger.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <optional>

namespace concordia::http {

struct ReviewOrderRouteDeps {
	std::function<lapilli::Json()> states;	//state_mirror::Mirror::view
	review_relay::Ledger* ledger = nullptr;
};

std::optional<lapilli::http::ServerResponse> handle_review_orders(const ReviewOrderRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
