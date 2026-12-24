// Domain: auto-loop
// 連合の台帳の受け手 (Nexus) から見た、作業を渡せるかと、渡した作業の今 (計画の決定 82)。
// 枠の空きの細かい判断は台帳と Nexus がする。ここは「今 On の受け手が 1 つでもいるか」だけを見て、誰も受け取れない作業で枠を埋めないようにする。
// Thread-safety: 純関数だけ。
#pragma once
#include "federation/task_ledger.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::auto_loop {

//プロジェクトの作業を受け取れる受け手が使う提供元 (claude を先に見る)。空きが無いだけの受け手は数える。
//つないだまま Off の受け手 (空きを 0 と申告) と、同じ作業を断った受け手は数えない
std::optional<std::string> taker(const std::vector<federation::RunnerView>& runners, const std::string& project, const std::vector<std::string>& declined_by = {},
	const std::optional<std::string>& provider = std::nullopt);
//どれかの作業を受け取れる受け手がいるか
bool any_taker(const std::vector<federation::RunnerView>& runners);

struct RunState {
	enum class Kind { Queued, Leased, Completed, AlreadyDone, Failed, NeedsHuman, Unknown };	//Unknown は、渡した後に返事が途絶えた
	Kind kind = Kind::Queued;
	std::string detail;	//結果の要約や理由
	bool has_taker = true;	//Queued のとき、受け取れる受け手がいるか
	bool declined = false;	//Queued のとき、断られたことがあるか
};
RunState run_state(const federation::TaskView& task, const std::vector<federation::RunnerView>& runners);

} // namespace concordia::auto_loop
