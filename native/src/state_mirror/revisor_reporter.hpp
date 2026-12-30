// Domain: state-mirror
// 子の側: 同じ PC の Revisor の PR の状態を読み、封筒にして管制へ送る (spec/feature/state-mirror.md 第 4 章)。
// 控えは持たない。続きから送れなければ、全部を読み直して、新しい epoch で送る。
// Revisor への口と管制への口は渡される。どちらの運び方 (管・443) にも、AI にも依らない。
// Thread-safety: thread-compatible (1 本の糸から step を呼ぶ)
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <deque>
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

enum class ReportStep {
	Sent,	//管制が受けた
	Quiet,	//変わっていない (前の確かめから間が無い)
	SourceAway,	//Revisor から読めない。確かめたことにしない
	ControlAway,	//管制に渡せない。同じ物を次に送り直す
	Resync,	//管制が続きを受けられない。次に全部を送る
	Refused,	//管制が断った。次に全部を送る
};

class RevisorReporter {
public:
	struct Ports {
		//答えの本文、または理由 (資格や中身は載せない)。state.wait は 10 秒待つことがある
		std::function<std::expected<Json, std::string>(std::uint16_t operation, const Json& params)> revisor;
		//封筒の本文を渡し、管制の答えを受ける
		std::function<std::expected<Json, std::string>(const std::string& envelope)> control;
		std::function<std::int64_t()> now_ms;
		std::function<std::string()> new_epoch;	//推測できない番号
	};
	struct Identity {
		std::string environment_id;
		std::string worker_id;
		std::int64_t generation = 0;
	};
	RevisorReporter(Identity identity, Ports ports) : identity_(std::move(identity)), ports_(std::move(ports)) {}

	//1 回分。呼ぶ側は Away と Refused の後に間を置く
	ReportStep step();
	//Away と Refused の理由
	[[nodiscard]] const std::string& reason() const { return reason_; }

private:
	ReportStep flush();
	std::expected<Json, std::string> records(const Json& query);
	ReportStep read_all(const Json& position);
	void add(const char* kind, std::int64_t observed_at, Json items, std::int64_t part = 0, bool last = false);
	std::vector<Json> changed(const Json& records);

	const Identity identity_;
	const Ports ports_;
	std::string reason_;

	bool whole_ = true;	//次に全部を送る
	std::int64_t whole_at_ = 0;
	Json position_;	//Revisor の epoch と位置
	std::string latest_;	//見た中で、いちばん新しい updatedAt
	std::map<std::string, std::string> sent_;	//PR ごとの、送った中身の印

	std::set<std::string> unreadable_;	//決めた形にできなかった PR

	std::string epoch_;
	std::int64_t sequence_ = 0;
	std::int64_t confirmed_at_ = 0;
	std::deque<std::string> pending_;	//まだ受けたと言われていない封筒
};

//PR の記録から、送る 1 件を作る。決めた項目だけを写し、鍵の形をした文は伏せる
Json local_pr_item(const Json& record);

} // namespace concordia::state_mirror
