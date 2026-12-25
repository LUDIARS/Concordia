// Domain: http-interface
// 試験の占有と確認の口 (P7f)。TS 版の次の写し:
//   GET  /v1/testing                     src/api/testing.ts ({claims: 生きている宣言})
//   POST /v1/testing/claim               宣言。{session_id, service, branch?, note?} → {ok, claim, conflicts}
//   POST /v1/testing/release             解放。{session_id, service?} (service 無しは全部) → {ok, released}
//   GET  /v1/confirm                     src/api/confirm.ts ({confirms: 未決着の確認})
//   POST /v1/confirm/{start|ok|ng}       {service, session_id?, reason?} → ConfirmActionResult (ok なら 200、違えば 409)
//                                        起動・停止を伴うので、前後で試験の占有を開け閉めする (宣言者は session_id か confirm:<service>)
//                                        管理トークンが要る。だれが始め、だれが OK を出したかは、session_id でなくその証明で記録する (http/admin_guard.hpp の human_proof)
// 書く口 (POST) は TestWorkflow の旗 (CONCORDIA_WORKFLOW_TEST_ENABLED=1) が無ければ TS 版のゲートと同じ 409 workflow_disabled。
// 読む口 (GET) は旗によらず答える (計画の決定 42)。
// TS 版は宣言がぶつかったとき両方のセッションへ警告を inject した。C++ 版の Cc にはセッションが無いので、
// 同じ文を Discord の管制チャンネルへ出し (on_conflict)、管制カード (testing-conflict) を写し直す (on_changed)。
// 宣言の branch を TS 版はセッションの作業ブランチで補ったが、C++ 版はセッションを持たないので本文の値だけ。
// 起動・ビルドは分単位で掛かるので、確認の操作は専用の作業の列 (1 本) で答える (is_confirm_action)。
#pragma once
#include "checkouts/claims.hpp"
#include "http/access.hpp"
#include "release/confirm.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

struct TestingRouteDeps {
	bool workflow_enabled = false;
	//無ければ /v1/testing は生やさない (404)
	checkouts::ClaimsRepository* claims = nullptr;
	//無ければ /v1/confirm は生やさない (404。TS 版の「未注入なら生えない」)
	release::ConfirmService* confirm = nullptr;
	//POST /v1/testing/claim で、同じサービスを別の宣言者がテスト中だったとき
	std::function<void(const std::string& service, const std::string& claimer, const std::string& note,
		const std::vector<checkouts::TestClaim>& conflicts)>
		on_conflict;
	//宣言・確認の台帳が変わったとき (管制カードを写し直す)
	std::function<void()> on_changed;
	//確認の操作が通ったとき (action は start | ok | ng、principal は操作した人)。P7g でデプロイ通知のチャンネルへ出す
	std::function<void(const std::string& action, const std::string& service, const std::string& principal, const release::ConfirmActionResult& result)>
		on_confirm_result;
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
};

//TS 版 workflowDisabledBody("test")
lapilli::Json workflow_disabled_body_test();

std::optional<lapilli::http::ServerResponse> handle_testing(const TestingRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

//DB を読む口 (作業の列で答える)
bool testing_needs_lane(const lapilli::http::ServerRequest& request);
//POST /v1/confirm/{start|ok|ng} (確認の作業の列で答える)
bool is_confirm_action(const lapilli::http::ServerRequest& request);

struct LocalAnswer {
	int status = 200;
	lapilli::Json body;
};
//Discord の /confirm が使う手元の呼び出し (TS 版は自分の HTTP を叩いた。同じ status と本文を返す)。principal は、呼ぶ側が確かめた操作者
LocalAnswer confirm_list_local(const TestingRouteDeps& deps);
LocalAnswer confirm_action_local(const TestingRouteDeps& deps, const std::string& action, const lapilli::Json& body, const std::string& principal);

} // namespace concordia::http
