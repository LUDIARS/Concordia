// Domain: http-interface
// Nexus の観測から作る、監視の画面とセッションの一覧の口 (計画の決定 49・57)。形は TS 版と同じ。
//   GET /v1/monitor                       動いている・途絶えた・終わった走行と、プロジェクトごとの数
//   GET /v1/monitor/conflicts?repo=       同じプロジェクトで動いている走行 (repo は必須)
//   GET /v1/monitor/metrics               機械の負荷。C++ 版は測らないので {"snapshot": null}
//   GET /v1/monitor/metrics/session/:id   走行ごとの負荷。同じ理由で series は空
//   GET /v1/machines                      機械 (拠点) ごとの走行の数。報告の無い機械は state: "unknown" (nexus/machine_view.hpp)
//   GET /v1/control/sessions              管制の画面の「動いているセッション」。拠点の口を立てていなければ 409 control_disabled
// 見せるのは /v1/nexus/observations と同じく、管理者に全拠点、持ち主に自分の拠点だけ。
#pragma once
#include "http/access.hpp"
#include "nexus/intake.hpp"
#include "nexus/machine_view.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

struct MonitorRouteDeps {
	nexus::ObservationStore* observations = nullptr;	//無ければ 503
	bool accepts_observations = false;	//連合の口を立てていて、観測を受けられる
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID (CONCORDIA_NEXUS_OWNERS)
	std::function<std::int64_t()> now_ms;
	std::function<std::vector<std::string>()> workspace_roots;	//無ければ空
	std::function<std::vector<nexus::MachineSite>()> sites;	//有効な拠点。無ければ、観測のある拠点だけ
};

//path が上の口なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_monitor(const MonitorRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
