// Domain: http-interface
// /v1/nexus — Nexus から観測とカードを受ける口と、観測を見る口 (spec/feature/nexus-cc-intake.md)。
//   POST /v1/nexus/observations   走行の観測 (拠点のトークンで名乗る)
//   POST /v1/nexus/cards          人の判断が要るカード (管制カードへ写す。出所 nexus-judgment:<拠点 ID>)
//   GET  /v1/nexus/observations   観測の写し (管理者は全拠点、持ち主は自分の拠点だけ)
//   POST /v1/nexus/usage          走行ごとの使用量 (拠点のトークンで名乗る。CONCORDIA_NEXUS_USAGE=1 のときだけ。切のときは 503 nexus_usage_disabled)
//   GET  /v1/nexus/usage          使用量の集計 ?unit=day|week&days=N (管理者は全拠点、持ち主は自分の拠点だけ)
//   GET  /v1/nexus/answers        カードへの持ち主の回答のうちまだ渡していないもの (拠点のトークンで名乗る)
//   POST /v1/nexus/answers/ack    受け取った回答を渡し済みにする (拠点のトークンで名乗る)
//   POST /v1/control/cards/:id/answer  Nexus のカードへ持ち主が答える (持ち主本人だけ)
// 受ける口は loopback か tailnet の接続元だけで、トンネル由来 (公開側) は断る。Cc から Nexus の AI は起動しない。
#pragma once
#include "control_cards/repository.hpp"
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "http/nexus_caller.hpp"
#include "nexus/answers.hpp"
#include "nexus/intake.hpp"
#include "nexus/usage_view.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace concordia::http {

struct NexusRouteDeps {
	federation::SitesRepo* sites = nullptr;	//無ければ 503 (連合の口を立てていない)
	nexus::ObservationStore* observations = nullptr;
	//観測を写した後に呼ぶ (出来事の一覧)。ignored は、古いので写さなかった走行。投げない物を渡す
	std::function<void(const std::string& site_id, const nexus::ObservationReport& report, const std::vector<std::string>& ignored)> observed;
	control_cards::ControlCardRepository* cards = nullptr;	//無ければカードは 503
	nexus::AnswerRepository* answers = nullptr;	//無ければ回答は 503
	nexus::UsageViewDeps usage;	//store が無ければ使用量は 503
	bool usage_write_enabled = false;	//CONCORDIA_NEXUS_USAGE=1
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID (CONCORDIA_NEXUS_OWNERS)
	std::function<std::int64_t()> now_ms;
	std::function<std::string()> new_id;
};

//名乗りを確かめた後の受け。ワーカーが運んだ物 (http/loop_call.hpp) もここを通る
lapilli::http::ServerResponse take_cards(const NexusRouteDeps& deps, const std::string& site_id, const std::string& body);
lapilli::http::ServerResponse pending_answers(const NexusRouteDeps& deps, const std::string& site_id);
lapilli::http::ServerResponse ack_answers(const NexusRouteDeps& deps, const std::string& site_id, const std::string& body);

//path が /v1/nexus か /v1/nexus/... なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_nexus(const NexusRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

//path が /v1/control/cards/:id/answer なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_card_answer(const NexusRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
