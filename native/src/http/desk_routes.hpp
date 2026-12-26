// Domain: http-interface
// 依頼窓口の口と管制カードの人の捌きの口 (P7h、計画の決定 44)。TS 版の次の写し:
//   POST  /v1/desk/requests                    src/api/desk.ts (受付。受付キーで冪等)
//   GET   /v1/desk/requests                    一覧 (新しい順、?limit=1〜200、既定 50)
//   GET   /v1/desk/requests/:id                詳細 (依頼のカード・対象の候補)
//   POST  /v1/desk/requests/:id/project        対象プロジェクトを選ぶ (routing_issue = project のときだけ)
//   POST  /v1/desk/requests/:id/retry-launch   台帳へ積み直す (routing_issue = launch のときだけ。推奨 C3 の読み替え)
//   POST  /v1/desk/requests/:id/claim          ランナーの着手の確認 ({session_id: 台帳の貸出の持ち主のランナー ID})
//   PATCH /v1/control/cards/:id                src/api/control-cards.ts (人の捌きと「済み」)
// 入力の検査は TS 版の zod の文言と順番のまま (400 の detail は issues の message の配列)。応答はすべて no-store。
// 依頼者の扱い (C++ 版): 管理トークン、または同じオリジンの画面からの持ち主の SSO (solo は持ち主の利用者、org は管理の役割)
// の依頼を持ち主からの依頼 (requester_trusted) とし、それ以外 (loopback でトークン無しを含む) は外からの依頼として
// 台帳に untrusted_input で積む (専用の組織ランナーだけが受け取る)。
// 窓口を止めている (CONCORDIA_DESK が 1 でない) とき、受付は TS 版と同じく既存の再送だけを返し新しい依頼は 503 desk_disabled。
// C++ 版は project・retry-launch・claim も 503 desk_disabled にする (読む口は答える)。
// カードは見られない人 (持ち主の付いたカードの持ち主・管理者でない人) には 404。
#pragma once
#include "config/mode.hpp"
#include "control_cards/repository.hpp"
#include "desk/service.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct DeskRouteDeps {
	//無ければ /v1/desk は生やさない (404)
	desk::DeskService* service = nullptr;
	//無ければ PATCH /v1/control/cards/:id は 503 cards_unavailable、依頼のカードは空
	control_cards::ControlCardRepository* cards = nullptr;
	config::ModeDecision mode;
	//その source_key の起動の提案があるか (あるカイゼンのカードは「済み」にできない)
	std::function<bool(const std::string& source_key)> has_proposal;
	//人の操作で依頼が変わったとき (カードの同期・スレッドの知らせ・振り分けの前倒し)
	std::function<void(const desk::DeskRequest&)> on_change;
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
};

std::optional<lapilli::http::ServerResponse> handle_desk(const DeskRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

//DB を読む口 (作業の列で答える)
bool desk_routes_need_lane(const lapilli::http::ServerRequest& request);

//依頼の JSON (TS 版 view)。open_cards は依頼のカードのうち開いているもの
lapilli::Json desk_request_json(const desk::DeskRequest& request, std::size_t open_cards);

//持ち主からの依頼か (上の説明)
bool desk_requester_trusted(const config::ModeDecision& mode, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
