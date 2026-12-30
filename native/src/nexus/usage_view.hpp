// Domain: nexus-intake
// 使用量の見せ方 (計画の §9)。GET /v1/nexus/usage の集計と、費用の画面が呼ぶ /v1/cost/* の本文 (形は TS 版と同じ) を作る。
//   - 管理者には全拠点と Cc 自身の AI、持ち主には自分の拠点だけ。合計も見せてよい行だけから作る
//   - 報告の無い拠点は 0 ではなく null (不明)。Discord・Slack には出さない
// Thread-safety: thread-safe (UsageStore と渡された関数に任せる)。
#pragma once
#include "hub/hub_board.hpp"
#include "nexus/machine_view.hpp"
#include "nexus/usage.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace concordia::nexus {

struct UsageViewDeps {
	UsageStore* store = nullptr;	//無ければ使えない (DB が無い)
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID (CONCORDIA_NEXUS_OWNERS)
	std::function<std::vector<MachineSite>()> sites;	//有効な拠点。連合の口を立てていなければ空の関数
	std::function<std::int64_t()> now_ms;
};

//集計の問い合わせ。from_day..to_day は日本時間の日
struct UsageQuery {
	std::int64_t from_day = 0;
	std::int64_t to_day = 0;
	bool weekly = false;	//期間ごとの行を週 (月曜始まり) でまとめる
};

lapilli::json::Json usage_summary_json(const UsageViewDeps& deps, const hub::Viewer& viewer, const UsageQuery& query);
//GET /v1/cost/overview。headOffice は Cc 自身の AI、subsidiaries は拠点ごとの行、channels は動いている走行
lapilli::json::Json cost_overview_json(const UsageViewDeps& deps, const hub::Viewer& viewer);
//GET /v1/cost/timeseries。走行の分は、最後に使った時刻の升目に全部入れる
lapilli::json::Json cost_timeseries_json(const UsageViewDeps& deps, const hub::Viewer& viewer, std::int64_t since_sec, std::int64_t bucket_sec);

} // namespace concordia::nexus
