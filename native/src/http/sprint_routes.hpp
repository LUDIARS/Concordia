// Domain: http-interface
// スプリントの人の判断の口 (TS 版 src/api/sprint-dialogues.ts と control-cards.ts の sprints。計画の決定 62、P9)。
//   GET /v1/control/sprints  管制の画面に出す今の様子 (読むだけ。正本は Actio)
//   GET|PUT /v1/sprint-dialogues/:key・GET /v1/sprint-dialogues/events・POST /v1/sprint-dialogues/events/:id/ack  Actio だけが使う
// Actio の口は同じ機械からの、ブラウザでも中継でもない要求だけ。人の答えを作る口は無い (Discord のボタンからだけ)。
// 書くのは CONCORDIA_SPRINT_DIALOGUES=1 のときだけ
#pragma once
#include "sprints/ledger.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

struct SprintRouteDeps {
	sprints::Ledger* ledger = nullptr;	//DB が無ければ 503
	bool write_enabled = false;
};
std::optional<lapilli::http::ServerResponse> handle_sprints(const SprintRouteDeps& deps, const lapilli::http::ServerRequest& request);

} // namespace concordia::http
