// Domain: auto-loop
// オートループの状況の見せ方 (計画の決定 87)。
//   管理者の画面  GET /v1/admin/auto-loop の形は TS 版と同じで、全部の拠点を合わせる。足した欄は managedBy・sites・claims
//   持ち主        自分の拠点の状況と、持っている作業だけ
// 合わせ方: スイッチはどれかの拠点が入なら入。処理中などの件数は足す。待ちの件数だけは、同じ作業を何台もが数えているので、いちばん多い拠点の数にする。
// 15 分報告の無い拠点は、合わせた数に入れない。作業の題は集めていないので、どこにも出ない。
// Thread-safety: thread-safe (Store と渡された関数に任せる)。
#pragma once
#include "auto_loop/store.hpp"
#include "hub/hub_board.hpp"
#include "nexus/machine_view.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace concordia::auto_loop {

struct ProjectName {
	std::string code;
	std::string project;
};

struct ViewDeps {
	Store* store = nullptr;	//無ければ使えない (DB が無い)
	bool enabled = false;	//CONCORDIA_NEXUS_LOOP=1
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::vector<nexus::MachineSite>()> sites;	//拠点の名前。無ければ ID だけ
	std::function<std::vector<ProjectName>()> projects;	//プロジェクトの登録簿
	std::function<std::int64_t()> now_ms;
};

org::Json admin_loop_json(const ViewDeps& deps);
org::Json own_loop_json(const ViewDeps& deps, const hub::Viewer& viewer);

} // namespace concordia::auto_loop
