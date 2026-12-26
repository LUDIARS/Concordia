// Domain: nexus-intake
// Nexus の観測を、画面が読む TS 版のセッションの形に直す (計画の決定 49・57)。
//   - 監視の画面 (`/v1/monitor`) の行は src/api/sessions/shared.ts の serializeSession と同じ形
//   - 管制の画面 (`/v1/control/sessions`) の行は src/control-session の進捗ボードの行 + プランと進捗
// Cc の C++ 版はセッションを持たないので、観測に無い欄は null か空 (作った値を入れない)。
// どれも入出力の無い関数。誰に見せてよいかは visible_sessions が拠点の持ち主で決める。
#pragma once
#include "hub/hub_board.hpp"
#include "nexus/intake.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::nexus {

struct SessionView {
	std::string site_id;
	Observation observation;
	std::int64_t observed_at_sec = 0;	//読めなければ受けた時刻
	std::int64_t received_at_ms = 0;
	bool stale = false;	//受けてから 15 分を過ぎた (kStaleAfterMs)

	//TS 版の sessions.status。終わりは ended、状態が分からない・報告が途絶えた物は lost
	[[nodiscard]] std::string monitor_status() const;
};

//viewer に見せてよい拠点の観測だけ (新しく見えた順、同じ時刻は走行 ID の順)
std::vector<SessionView> visible_sessions(ObservationStore& store, const std::map<std::string, std::string>& owners, const hub::Viewer& viewer,
	std::int64_t now_ms);

//serializeSession と同じ形。開始の時刻は観測に無いので null
lapilli::json::Json monitor_session_json(const SessionView& session);
//GET /v1/monitor の本文
lapilli::json::Json monitor_json(const std::vector<SessionView>& sessions);

struct ConflictQuery {
	std::string repo;
	std::optional<std::string> branch;
	std::string exclude_session;
	bool workspace_root = false;
};
//GET /v1/monitor/conflicts の本文。観測は枝を持たないので、枝を名乗った呼び出しに衝突は返さない
lapilli::json::Json conflicts_json(const std::vector<SessionView>& sessions, const ConflictQuery& query);

//管制の進捗ボードの 1 行 + プランと進捗。終わった走行は載せない (呼ぶ側で除く)
lapilli::json::Json control_session_json(const SessionView& session);
//GET /v1/control/sessions の items (プロジェクト・走行 ID の順)
lapilli::json::Json control_sessions_json(const std::vector<SessionView>& sessions);

} // namespace concordia::nexus
