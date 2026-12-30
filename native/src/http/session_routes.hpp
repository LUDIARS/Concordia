// Lictor の会話状況リレーの受け口 (セッション登録 + transcript / event)。
// 契約は Lictor cpp/src/concordia.cpp と Lictor/spec/interface/concordia-client.md、形は TS 版
// src/api/sessions/ (lifecycle・events・relay・working-targets・end) と src/api/stat.ts・monitor.ts の写し。
//   POST   /v1/sessions                              登録 (id は Lictor 生成。応答に session 等、必須は 2xx JSON)
//   GET    /v1/sessions                              一覧 (検証用、?status=&limit=)
//   GET    /v1/sessions/:id                          詳細 + 直近 event + 件数 (検証用)
//   PATCH  /v1/sessions/:id                          current_task / branch / repo_path / metadata 等
//   PATCH  /v1/sessions/:id/working-targets          作業対象の追加・削除 (metadata.working_targets)
//   DELETE /v1/sessions/:id                          終了 ({ok, session, report:null})
//   POST   /v1/sessions/:id/session-end-done         終了の完了
//   POST   /v1/sessions/:id/launch-stage             起動段階の報告 (event として保存)
//   POST   /v1/sessions/:id/event                    {kind, payload?, ts?}
//   POST   /v1/sessions/:id/transcript-frame         {seq, kind, payload} -> {ok, persisted}
//   GET    /v1/sessions/:id/pending-tasks            {tasks:[]} (配送は持たない)
//   GET    /v1/sessions/:id/discord-channels         404 (Discord 中継は持たない。Lictor の再試行を止める)
//   POST   /v1/stat/:id                              {payload, ts?} を session_stats へ保存のみ
//   GET    /v1/monitor/conflicts?repo=&branch=&exclude_session=  登録セッションから算出
// CONCORDIA_SESSIONS=1 のときだけ生やす (repo が無ければ 404)。WS /ws は http/ws_server が同じ
// ポートで受ける。chat・delegation 等は対象外 (404 のまま)。
#pragma once
#include "http/relay_binding.hpp"
#include "sessions/repository.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct SessionRouteDeps {
	//無ければ /v1/sessions 等は生やさない (404)
	sessions::SessionRepository* repo = nullptr;
	//epoch ミリ秒。空なら今の時刻
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
	RelayVerifier verify_relay{}; // 未接続時は管理者限定
};

std::optional<lapilli::http::ServerResponse> handle_sessions(const SessionRouteDeps& deps,
	const lapilli::http::ServerRequest& request, const RequestContext& context);

//DB を読む口 (作業の列で答える)
bool session_routes_need_lane(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
