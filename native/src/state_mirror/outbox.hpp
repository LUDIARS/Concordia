// Domain: state-mirror
// 子の側: 出どころ 1 つ分の封筒に番号を付けて並べ、管制が受けるまで持つ (spec/feature/state-mirror.md 第 3・4 章)。
// 控えは持たない。続きを受けてもらえなければ捨てて、次に全部を新しい epoch で送る。
// Thread-safety: thread-compatible
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <string>
#include <vector>

namespace concordia::state_mirror {

using lapilli::json::Json;

enum class ReportStep {
	Sent,	//管制が受けた
	Quiet,	//変わっていない (前の確かめから間が無い)
	SourceAway,	//正本から読めない。確かめたことにしない
	ControlAway,	//管制に渡せない。同じ物を次に送り直す
	Resync,	//管制が続きを受けられない。次に全部を送る
	Refused,	//管制が断った。次に全部を送る
};

//子の名乗り。管制は、接続で確かめた相手との照合にだけ使う
struct Reporter {
	std::string environment_id;
	std::string worker_id;
	std::int64_t generation = 0;
};
//封筒の本文を渡し、管制の答えを受ける。渡せなければ理由 (資格や中身は載せない)
using PutState = std::function<std::expected<Json, std::string>(const std::string& envelope)>;

inline constexpr std::int64_t kWholeEveryMs = 60LL * 60 * 1000;	//番号が合っていても、この間ごとに全部を送り直す
inline constexpr std::int64_t kConfirmEveryMs = 30'000;	//変わっていなくても、確かめたことを送る間

class Outbox {
public:
	Outbox(Reporter self, const char* source, PutState put) : self_(std::move(self)), source_(source), put_(std::move(put)) {}

	//前の番号を捨てて、snapshot で始める
	void restart(std::string epoch, std::int64_t observed_at, std::vector<Json> items, std::size_t unreadable = 0);
	void change(std::int64_t observed_at, std::vector<Json> items, std::size_t unreadable = 0);
	void confirm(std::int64_t observed_at, std::size_t unreadable = 0) { add("confirmed", observed_at, nullptr, unreadable); }
	//並んでいる物を送る。Sent なら空になった
	ReportStep flush(std::string& reason);

	[[nodiscard]] bool empty() const { return pending_.empty(); }
	//次は全部を送るか
	[[nodiscard]] bool wants_whole(std::int64_t now) const { return whole_ || now - whole_at_ >= kWholeEveryMs; }
	[[nodiscard]] bool wants_confirm(std::int64_t now) const { return now - observed_at_ >= kConfirmEveryMs; }

private:
	void add(const char* kind, std::int64_t observed_at, Json items, std::size_t unreadable, std::int64_t part = 0, bool last = false);

	Reporter self_;
	const char* source_;
	PutState put_;
	std::string epoch_;
	std::int64_t sequence_ = 0;
	bool whole_ = true;
	std::int64_t whole_at_ = 0;
	std::int64_t observed_at_ = 0;
	std::deque<std::string> pending_;	//まだ受けたと言われていない封筒
};

} // namespace concordia::state_mirror
