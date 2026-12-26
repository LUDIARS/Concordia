// Domain: nexus-intake
// 機械 (Nexus の拠点) の一覧 (計画の決定 68「報告の届かない機械は『不明』と見せる」)。GET /v1/machines の本文を作る。
// 欄は TS 版 (sessions を host でまとめた行) と同じで、host は拠点 ID。C++ 版は次を足す:
//   state   reporting (15 分以内に観測の報告を受けた) か unknown。unknown のとき、動いている・止まっているとは言わない
//   reason  unknown の理由: never_reported (この起動の間に報告が無い)・report_stale (報告が途絶えた)
// unknown の機械の active は null (0 と書かない)。1 度も報告の無い機械は、ほかの数も null。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include "nexus/session_view.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::nexus {

//見せてよい拠点 (登録簿の有効な行)
struct MachineSite {
	std::string site_id;
	std::optional<std::string> name;
	std::optional<std::int64_t> last_seen_at;	//連合の接続を最後に見た秒
	bool connected = false;	//いま連合の口につながっている
};

lapilli::json::Json machines_json(const std::vector<MachineSite>& sites, const std::vector<SessionView>& sessions, const ObservationStore& store, std::int64_t now_ms);

} // namespace concordia::nexus
