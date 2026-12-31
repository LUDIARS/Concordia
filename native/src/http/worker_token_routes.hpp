// Domain: http-interface
// ワーカーに渡すトークンを、人が出す・入れ替える・取り消す口 (spec/feature/worker-gate.md 第 3 章)。
//   GET  /v1/admin/worker-tokens                   一覧 (名前・拠点・出した人・期限・最後に使った時刻・つながっているか)。管理者か公開側でない loopback
//   POST /v1/admin/worker-tokens                   {worker, sites, days, thinking?, reviews?, loopSite?} 出す。答えの token は、この 1 度だけ。thinking: true は考える仕事も、reviews: true は審査の頼みも、loopSite は (sites の 1 つ) その拠点の持ち主のオートループも任せる
//   POST /v1/admin/worker-tokens/:worker/rotate    {days} 新しい物を出す。前の物は 1 時間だけ残る
//   POST /v1/admin/worker-tokens/:worker/revoke    取り消す。つながっていれば、すぐ切る
//   POST /v1/admin/worker-tokens/revoke-issued-by  {issuedBy} その人が出した物を全部取り消す → {workers}
//  端末から頼む時 (concordia-cli worker-token)。頼むのと受け取るのは管理トークン、許すのは下と同じ人だけ
//   POST /v1/admin/worker-tokens/requests          {action: issue・rotate・revoke, worker, sites?, days?, thinking?, reviews?, loopSite?} → {code, key, expiresAt}。まだ何も変えない
//   GET  /v1/admin/worker-tokens/requests/:code    その合言葉の頼みの中身
//   POST /v1/admin/worker-tokens/requests/:code/approve・decline
//   POST /v1/admin/worker-tokens/requests/collect  {key} → {state: waiting・approved・declined・failed, …}。approved の token は、この 1 度だけ
// 上の書く 4 つと approve・decline は、Cernere でログインした組織の管理者が、同じ画面から送った時だけ。管理トークン・loopback・道具の鍵では通さない。
// CONCORDIA_WORKER_GATE_URL が無ければ、どれも 503 worker_gate_disabled。
// Thread-safety: 状態を持たない (渡す関数の側が守る)。
#pragma once
#include "http/access.hpp"
#include "worker_gate/trust.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <expected>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace concordia::http {

struct IssuedToken {
	std::string token;	//秘匿値
	std::string expires_at;
};

struct OpenedRequest {
	std::string code;
	std::string key;	//秘匿値
	std::string expires_at;
};

struct WorkerTokenRouteDeps {
	bool local_enrollment = false;
	std::function<lapilli::Json()> list;	//無ければ 503
	//できなければ理由の語
	std::function<std::expected<IssuedToken, std::string>(const std::string& worker, const std::set<std::string>& sites, int days, const std::string& by, const worker_gate::Trust& trust)> issue;
	std::function<std::expected<IssuedToken, std::string>(const std::string& worker, int days, const std::string& by)> rotate;
	std::function<bool(const std::string& worker, const std::string& by)> revoke;	//使える物が無ければ false
	std::function<std::vector<std::string>(const std::string& issuer, const std::string& by)> revoke_issued_by;	//終わらせたワーカーの名前
	//端末からの頼み (worker_gate/token_requests.hpp)
	std::function<std::optional<OpenedRequest>(const lapilli::Json& ask)> open_request;
	std::function<std::optional<lapilli::Json>(const std::string& code)> request_of;
	std::function<bool(const std::string& code, const std::function<lapilli::Json(const lapilli::Json&)>& run)> decide;
	std::function<std::optional<lapilli::Json>(const std::string& key)> collect;
};

std::optional<lapilli::http::ServerResponse> handle_worker_tokens(const WorkerTokenRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
