// Domain: state-mirror
// 子の側: 同じ PC の Revisor の PR の状態を読み、封筒にして管制へ送る (spec/feature/state-mirror.md 第 4 章)。
// 控えは持たない。続きから送れなければ、全部を読み直して、新しい epoch で送る。
// Revisor への口と管制への口は渡される。どちらの運び方 (管・443) にも、AI にも依らない。
// Thread-safety: thread-compatible (1 本の糸から step を呼ぶ)
#pragma once
#include "state_mirror/outbox.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace concordia::state_mirror {

using lapilli::json::Json;

//Revisor の spec/interface/service-link.md の番号。state.wait は仮の番号
inline constexpr std::uint16_t kRevisorLocalPrList = 0x0801;
inline constexpr std::uint16_t kRevisorStateWait = 0x080D;

class RevisorReporter {
public:
	struct Ports {
		//答えの本文、または理由 (資格や中身は載せない)。state.wait は 10 秒待つことがある
		std::function<std::expected<Json, std::string>(std::uint16_t operation, const Json& params)> revisor;
		PutState control;
		std::function<std::int64_t()> now_ms;
		std::function<std::string()> new_epoch;	//推測できない番号
	};
	using Identity = Reporter;
	RevisorReporter(Identity identity, Ports ports) : ports_(std::move(ports)), outbox_(std::move(identity), "revisor", ports_.control) {}

	//1 回分。呼ぶ側は Away と Refused の後に間を置く
	ReportStep step();
	//Away と Refused の理由
	[[nodiscard]] const std::string& reason() const { return reason_; }

private:
	std::expected<Json, std::string> records(const Json& query);
	ReportStep read_all(const Json& position);
	std::vector<Json> changed(const Json& records);

	const Ports ports_;
	Outbox outbox_;
	std::string reason_;

	Json position_;	//Revisor の epoch と位置
	std::string latest_;	//見た中で、いちばん新しい updatedAt
	std::map<std::string, std::string> sent_;	//PR ごとの、送った中身の印

	std::set<std::string> unreadable_;	//決めた形にできなかった PR
};

//PR の記録から、送る 1 件を作る。決めた項目だけを写し、鍵の形をした文は伏せる
Json local_pr_item(const Json& record);

} // namespace concordia::state_mirror
