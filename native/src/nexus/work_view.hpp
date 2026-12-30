// Domain: nexus-intake
// 作業の一覧の見せ方 (計画の決定 71)。
//   自分だけ   見る人が持ち主の拠点の作業を、題と状態まで全部。管理者でも他人の題はここに出ない
//   組織全体   プロジェクトごとの件数と状態だけ。人の名前・拠点・題・時刻は出さない (管理者にも同じ)。
//              org_details (CONCORDIA_NEXUS_WORK_ORG_DETAILS=1) のときだけ、名乗った人に題と拠点の名前も出す
//   画面の口   TS 版の GET /v1/work/repos と同じ形。1 つのプロジェクトを 1 つのリポジトリとして並べ、sessions には見せてよい作業だけを入れる
// 15 分のあいだ報告に出てこない、終わっていない作業は unknown (画面の口では lost)。
// Thread-safety: thread-safe (WorkStore と渡された関数に任せる)。
#pragma once
#include "hub/hub_board.hpp"
#include "nexus/machine_view.hpp"
#include "nexus/work.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace concordia::nexus {

struct WorkViewDeps {
	WorkStore* store = nullptr;	//無ければ使えない (DB が無い)
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::vector<MachineSite>()> sites;	//拠点の名前。無ければ ID を出す
	std::function<std::int64_t()> now_ms;
	bool org_details = false;
};

lapilli::json::Json own_work_json(const WorkViewDeps& deps, const hub::Viewer& viewer);
lapilli::json::Json org_work_json(const WorkViewDeps& deps, const hub::Viewer& viewer);
lapilli::json::Json work_repos_json(const WorkViewDeps& deps, const hub::Viewer& viewer);

} // namespace concordia::nexus
