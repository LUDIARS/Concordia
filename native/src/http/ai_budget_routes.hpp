// Domain: http-interface
// Cc が委託する「考える仕事」の予算の口 (計画の決定 71。TS 版 src/api/org-budgets.ts のうち、組織と Cc 自身の段・停止・記録)。
//   GET /v1/admin/budgets/org[/:vendor]・PUT /org/:vendor・GET|PUT /self・GET|PUT /stop・GET /{ledger|refusals|log}
// 読み出しを含めて管理トークンを求める。金額は USD で受け、USD で返す。
// 会社・人・依頼者の鍵 (/companies・/people・/hmac-keys) は写さないので、一覧は空で返し、書く口は理由付きの 404。
#pragma once
#include "ai/budget.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct AiBudgetRouteDeps {
	ai::BudgetStore* budget = nullptr;	//無ければ 503 ai_budget_unavailable
	bool write_enabled = false;	//CONCORDIA_DELEGATED_THINKING=1。切のとき書くと 503 ai_disabled
};

std::optional<lapilli::http::ServerResponse> handle_ai_budget(const AiBudgetRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
