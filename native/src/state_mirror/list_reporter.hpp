// Domain: state-mirror
// 子の側: 子が手元に持つ短い一覧 (自分の様子、Nexus が申告した能力) を、変わった分だけ管制へ送る。
// 一覧はその場で全部読めるので、変わるまで待つ操作は要らない。消えた物は、消えたと送る。
// Thread-safety: thread-compatible (1 本の糸から step を呼ぶ)
#pragma once
#include "state_mirror/outbox.hpp"

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace concordia::state_mirror {

class ListReporter {
public:
	struct Ports {
		std::function<std::vector<Json>()> items;	//今の全部。1 件の形は envelope.hpp の Item
		PutState control;
		std::function<std::int64_t()> now_ms;
		std::function<std::string()> new_epoch;	//推測できない番号
	};
	ListReporter(Reporter self, const char* source, Ports ports) : ports_(std::move(ports)), outbox_(std::move(self), source, ports_.control) {}

	//1 回分。呼ぶ側が間を置く
	ReportStep step();
	[[nodiscard]] const std::string& reason() const { return reason_; }

private:
	Ports ports_;
	Outbox outbox_;
	std::string reason_;
	std::map<std::string, std::string> sent_;	//対象ごとの、送った中身
};

} // namespace concordia::state_mirror
