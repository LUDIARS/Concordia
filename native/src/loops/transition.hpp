// Domain: workflow-loops
// 段が移ったか、何周めか、の判定 (spec/feature/workflow-loops.md 第 3 章)。
// 元の台帳が周を数えていればそれを使い、数えていなければ「周の終わりの状態 → 始まりの状態」で 1 足す。
// Thread-safety: 純関数だけ。
#pragma once
#include "loops/model.hpp"

namespace concordia::loops {

//記録の 1 行 (前の段は、1 つ前の行の step)
struct Recorded {
	std::int64_t turn = 0;	//1 件の中の通し番号。1 から
	std::int64_t lap = 1;
	std::string step;
	std::string reason;	//name_of(Reason)
	std::int64_t at = 0;
	bool operator==(const Recorded&) const = default;
};

//移った理由の決まった語。自由な文は残さない
enum class Reason { first_seen, advanced, went_back, new_lap, changed };
std::string_view name_of(Reason value);

//last の次に足す行。移っていなければ nullopt。終わった物は、前に記録があるときだけ足す
std::optional<Recorded> next_record(const Workflow& workflow, const std::optional<Recorded>& last, const Item& item, std::int64_t now_ms);

//記録から、終わった周を出す (古い順)。今の周は入れない
std::vector<PastLap> past_laps(const std::vector<Recorded>& rows);

} // namespace concordia::loops
