// Domain: http-interface
// P7c の HTTP の口 (TS 版 src/api/taskflow-triage.ts・taskflow-confirmations.ts・taskflow.ts の GET /overview の写し)。
//   GET  /v1/admin/taskflow-triage[?date=YYYY-MM-DD]   棚卸しの 1 日分 (無ければ 404)
//   POST /v1/admin/taskflow-triage/run                 今日の棚卸しを始める (202。動かせなければ 409)
//   GET  /v1/admin/taskflow-confirmations[?date=]      確認チェックシートの日とプロジェクトの一覧 ({sheet})
//   GET  /v1/admin/taskflow-confirmations/:date/projects/:project[?page=]  1 ページ 25 件 ({items})
//   POST /v1/admin/taskflow-confirmations/:date/projects/:project          確認の結果を預ける (202 {accepted, skipped})
//   GET  /v1/taskflow/overview                         Cc のタスクの一覧 (Actio の写し)
//   POST /v1/control/cards/:id/answer                  棚卸しのカード (actio-triage:) への答え (決定 39。他のカードは Nexus の口へ回す)
// 守りは TS 版と同じ: 棚卸しと一覧は入口 (Web SSO) だけ。確認チェックシートは SSO の owner / admin か、公開側でない
// localhost 宛ての loopback (転送のヘッダー無し) だけ。書き込みは同じオリジン (sec-fetch-site と origin) だけ。
// 棚卸しのカードへの答えは C++ 版で足した口 (TS 版は Discord の質問) なので、管理者 (SSO の owner / admin・管理トークン) か
// 公開側でない loopback だけにする。
#pragma once
#include "control_cards/repository.hpp"
#include "http/access.hpp"
#include "taskflow/overview.hpp"
#include "taskflow/runtime.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

//棚卸しの読み書き (TriageRuntime の口。テストで差し替える)。どれも「この拠点では動かせない」は nullopt
struct TaskflowTriageApi {
	std::function<std::optional<lapilli::Json>(const std::optional<std::string>& date)> read;
	std::function<std::optional<std::string>()> run;
	std::function<std::optional<lapilli::Json>(const std::optional<std::string>& date)> checksheet;
	std::function<std::optional<lapilli::Json>(const std::string& date, std::int64_t project, std::int64_t page)> confirmation_page;
	std::function<std::optional<std::int64_t>(const std::string& date, std::int64_t project,
		const std::vector<taskflow::ConfirmationSelection>& selections, const std::string& actor)>
		submit;
};

//runtime の口 (null なら全部 nullopt を返す口)
TaskflowTriageApi triage_api(taskflow::TriageRuntime* runtime);

struct TaskflowRouteDeps {
	TaskflowTriageApi triage = triage_api(nullptr);
	//一覧の本体 (問い合わせ → 応答の JSON)。Actio の失敗は ActioError で投げる。空なら /v1/taskflow/overview は 503
	std::function<lapilli::Json(const taskflow::OverviewQuery&)> overview;
	//棚卸しのカードへの答え。どちらかが無ければ棚卸しのカードの答えは受けない (Nexus の口へ回す)
	control_cards::ControlCardRepository* cards = nullptr;
	taskflow::TriageRuntime* runtime = nullptr;
};

//JS の Number(text) (z.coerce.number)。NaN は nullopt
std::optional<double> js_number(std::string_view text);

//確認チェックシートの「ローカルの管理者」(TS 版 isLocalAdmin): Host が localhost / 127.0.0.1 / [::1]、公開側でない、
//転送のヘッダーが無い、接続元が loopback
bool is_local_admin(const lapilli::http::ServerRequest& request, const RequestContext& context);

//path が上の口なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_taskflow(const TaskflowRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
