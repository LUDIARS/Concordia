// Domain: ana-engine
// 途絶・取消・復旧の受入で共に使う筋書きとフロー (acceptance_recovery・acceptance_cancel・acceptance_contradiction)
#pragma once
#include "ana/acceptance/rig.hpp"

namespace concordia::ana::acceptance {

//棚に置く依頼が、受け付けられて動いている所まで進める
inline std::string moving(Rig& rig) {
	rig.kiln().behave = nullptr;
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	return id;
}
inline std::string active(Rig& rig, const std::string& run) { return rig.run(run).active_kick; }
//置いた後に人の受け取りを待つ。その間 run は開いたまま
inline Json with_sign_off() {
	auto flow = input("flow-shelve");
	flow["states"][1]["result"]["seen"] = "sign";
	flow["states"].push_back({{"id", "sign"}, {"summary", "人が見て受け取る"},
		{"decision", {{"role", "keeper"}, {"command", "受け取る"}, {"reason", "人の目で確かめる"}, {"expiresMs", 3600000}}},
		{"result", {{"approved", "finished"}, {"denied", "halted"}, {"expired", "late"}}}});
	return flow;
}
inline Json with_mirror(Json flow) {
	flow["states"][1]["fallback"]["readSubject"] = "shelf.mirror.read";
	return flow;
}
//見えなくなった棚を見つけられず、もう一度置く
inline Json with_second_try() {
	auto flow = input("flow-shelve");
	flow["states"][0]["maxVisits"] = 2;
	flow["states"][1]["maxVisits"] = 2;
	flow["states"][1]["result"]["missing"] = "place";
	return flow;
}

} // namespace concordia::ana::acceptance
