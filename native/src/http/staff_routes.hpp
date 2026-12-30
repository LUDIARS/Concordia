// Domain: http-interface
// /v1/staff — 社員名簿 (役職権限登録リスト) の口 (TS 版 src/api/staff.ts の写し)。
//   GET    /v1/staff[?platform=discord|slack]  名簿・件数・役職と操作の凡例
//   POST   /v1/staff                           手動登録 (まだ発言していない人に役職を先付け)
//   PATCH  /v1/staff/:platform/:userId         役職 / メモの更新
//   DELETE /v1/staff/:platform/:userId         名簿から削除
// 名簿は権限の正本なので、更新は管理トークン (x-concordia-admin-token) が一致したときだけ受ける
// (TS 版 api/admin-actor-guard.ts と同じ status と本文)。loopback であることは本人の証明にしない。
// 入力の検査の文言は TS 版の zod (v3) の既定の文言に合わせる (invalid_body の detail は flatten() の形)。
#pragma once
#include "http/access.hpp"
#include "staff/repository.hpp"

#include <lapilli/http/server.hpp>

#include <functional>

namespace concordia::http {

struct StaffRouteDeps {
	staff::StaffRepository* repo = nullptr;
	//役職が変わりうる更新の後に呼ぶ (TS 版の staff.access_changed。Discord / Slack の権限の見直しに使う)
	std::function<void(staff::Platform)> access_changed;
};

//path が /v1/staff か /v1/staff/... なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_staff(const StaffRouteDeps& deps,
	const lapilli::http::ServerRequest& request, const RequestContext& context);

//管理トークンで断るときの応答 (通すなら nullopt)
std::optional<lapilli::http::ServerResponse> admin_actor_rejection(web_sso::AdminActor actor);

} // namespace concordia::http
