// Domain: ana-engine
// 人の判断の受入で共に使うタスクとフロー (acceptance_decision・acceptance_approval)
#pragma once
#include "ana/acceptance/rig.hpp"

namespace concordia::ana::acceptance {

inline TaskBasis task(std::string revision = "rev-a") {
	return {"guild", "garden", "task-9", std::move(revision), "束を棚に置く", {}, {{"placed", "def-placed-1"}, {"visible", "def-visible-1"}}, false};
}
//最後に、サービスを呼ばない人の判断を足したフロー
inline Json with_sign_off() {
	auto flow = input("flow-shelve");
	flow["states"][1]["result"]["seen"] = "sign";
	flow["states"].push_back({{"id", "sign"}, {"summary", "人が見て受け取る"},
		{"decision", {{"role", "keeper"}, {"command", "受け取る"}, {"reason", "人の目で確かめる"}, {"expiresMs", 3600000}}},
		{"result", {{"approved", "finished"}, {"denied", "halted"}, {"expired", "late"}}}});
	flow["criteria"].push_back({{"id", "signed"}, {"state", "sign"}, {"outcome", "approved"}});
	return flow;
}

} // namespace concordia::ana::acceptance
