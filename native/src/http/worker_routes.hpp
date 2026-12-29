// Domain: http-interface
// ワーカー用 Cc (CONCORDIA_ROLE=worker) が、同じ PC の Nexus とランナーに出す口 (spec/feature/session-run-relay.md)。
//   GET  /health・/api/health・/v1/health
//   GET  /v1/nexus/session-runs、POST /v1/nexus/session-runs/{launch|receipt}      拠点の名乗りごと管制へ渡す
//   POST /v1/session-runs/attempts/{claim|report|finish}      claim には、この環境の交換用の資格をここで付ける
// 道と本文と答えは管制の口と同じ。判断も控えも持たない。受けるのは、この機械の中のサービスからの直の要求だけ。
//   503 control_unreachable   管制に届いていない。送り直してよい
//   504 control_no_answer     届いたか分からない。送り直しの答えで決める (台帳は同じ要求を 2 度数えない)
// Thread-safety: 状態を持たない (WorkerControl が守る)
#pragma once
#include "session_runs/answers.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <string>

namespace concordia::http {

//管制が答えた status と本文 (JSON の文字列のまま)
struct ControlAnswer {
	int status = 200;
	std::string body;
};
class WorkerControl {
public:
	virtual ~WorkerControl() = default;
	virtual ControlAnswer launcher(session_runs::LauncherCall call, const std::string& site, const std::string& token, const std::string& body) = 0;
	virtual ControlAnswer attempt(session_runs::AttemptCall call, const std::string& proof, const std::string& body) = 0;
};

struct WorkerRouteDeps {
	WorkerControl* control = nullptr;
	std::string exchange_credential;	//秘匿値。ランナーにも Nexus にも返さない
	std::function<lapilli::Json()> health;
};
lapilli::http::ServerResponse handle_worker(const WorkerRouteDeps& deps, const lapilli::http::ServerRequest& request);

} // namespace concordia::http
