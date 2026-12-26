// Domain: http-interface
// 配備とリリースの知らせの受け口 (P7g)。TS 版の次の写し:
//   - src/api/service-deployed.ts   POST /v1/events/service-deployed   (Excubitor が再起動の直後に呼ぶ)
//   - src/api/release-published.ts  POST /v1/events/release-published  (Revisor のリリースの公開)
//   - src/api/package-updates.ts    POST /v1/events/package-updates    (Excubitor の ergo-watch のパッケージ更新のお知らせ)
// 守りは TS 版と同じ x-excubitor-token (discord_config の excubitor_dispatch_token)。鍵が無ければ loopback の待ち受けだけ通す
// (C++ 版は公開側から来た要求も断る)。答えは TS 版と同じ: 401 unauthorized → 400 invalid_body → (パッケージ更新はチャンネルが
// 無ければ 503 not_configured) → 重複なら 200、それ以外は 202 (パッケージ更新は常に 202)。
// 台帳と同じチャンネルへは TS 版も書くので、CONCORDIA_DEPLOY_NOTICES=1 のときだけ受ける (切なら 503 deploy_notices_disabled)。
// 配り終えるのに 1 秒を超えるときは、受け付けたことだけを 202 {pending: true} で答え、残りは裏で配る (C++ 版だけ。deploy/notice_desk.hpp)。
//   - POST /v1/notices (C++ 版で足した物) ほかのサービスからの知らせ {notice_id, text}。サービスごとの鍵 (notices:write) で受け、管制のチャンネルへ
//     1 回だけ出す: 202、同じ notice_id は 200 duplicate、届かなければ 502 (同じ ID で送り直せる)、チャンネルが無ければ 503 not_configured
// POST 以外は 405 method_not_allowed (TS 版は 404)。
#pragma once
#include "deploy/notice_desk.hpp"
#include "deploy/runtime.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct DeployRouteDeps {
	//CONCORDIA_DEPLOY_NOTICES=1
	bool enabled = false;
	deploy::DeployNoticeRuntime* runtime = nullptr;
	//知らせを裏で配る所。空なら、配り終えるまで待って答える
	deploy::NoticeDesk* desk = nullptr;
	//待ち受けが 127.0.0.1 / localhost / ::1 か
	bool loopback_host = true;
	std::function<void(const std::string&)> log;
};

std::optional<lapilli::http::ServerResponse> handle_deploy_events(const DeployRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

//Discord・webhook・Revisor を待つので作業の列で答える
bool deploy_events_need_lane(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
