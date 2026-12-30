// Domain: team-discussion-conversation
// 静かになった議論の差分をまとめて AI通知 へ出す (TS 版 src/team-discussion-conversation/conversation.ts。計画の決定 71、P9-11)。
// 1 回の tick で 1 つだけ進める。最後の投稿から 5 分たった範囲を確保してまとめを頼み、差分があれば答えの後の tick から 1 分割ずつ届ける。
// 答えを待つ間も、できているまとめは届ける。頼むのは一度に 1 つ。委託 (delegated) なら待つのが長いので、チャンネルごとに 1 つ・全部で 8 つまで並べて頼み、
// 上げ直した後は同じ範囲・同じ名前で続ける。
// 失敗した範囲は、次の投稿が来たときに一緒に見直す。届いたか分からない投稿は送り直さない。
// Thread-safety: tick は 1 本の糸から呼ぶ。stop はどの糸からでもよい
#pragma once
#include "discussion/store.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::discussion {

struct RunResult {
	bool ok = false;
	std::string text;
};

struct Delivery : Scope {
	std::string through;
	std::string delta;
	int part = 0;
	std::optional<std::string> day;	//無ければ日ごとの投稿を使わない (移行前に途中まで届けた範囲)
};
//届けられないと分かった (送っていない)
class DeliveryRejected : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};
//あとで照らし合わせてやり直せる
class DeliveryRetryable : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct FacilitatorPorts {
	std::function<bool(const std::string& team_id)> owns_team;
	std::function<bool(const std::string& team_id)> history_ready;	//履歴を取り込み終えたチームだけを判定する
	std::function<std::optional<RunResult>(const std::string& key, const std::string& prompt, const std::vector<thinking::Image>& images)> run;	//まだなら nullopt
	EvidencePorts evidence;
	std::function<std::optional<Receipt>(const Delivery& delivery)> deliver;	//止めたら nullopt
	std::function<void(const std::string&)> warn;
	std::function<std::int64_t()> now;
	bool delegated = false;	//run の先が環境への委託
};

class Facilitator {
public:
	Facilitator(DiscussionStore& store, FacilitatorPorts ports) : store_(store), ports_(std::move(ports)) {}

	void tick();
	void stop() { stopping_ = true; }

private:
	void process_next();
	void evaluate(const Candidate& job);
	void ask(const Candidate& job);	//確保した範囲のまとめを頼む
	bool receive_evaluation(std::size_t index);	//答えを受け取って残したら true
	bool resume();	//前の起動で頼んだ範囲を 1 つ頼み直す
	void deliver(const Candidate& job);

	DiscussionStore& store_;
	FacilitatorPorts ports_;
	std::atomic<bool> stopping_{false};
	bool recovered_ = false;
	//まとめを頼んで、答えを待っている範囲
	struct Evaluation {
		Candidate job;
		std::string key;
		std::string prompt;
		std::vector<thinking::Image> images;
	};
	std::vector<Evaluation> waiting_;
	std::vector<Candidate> resuming_;	//前の起動で頼んだまま、まだ頼み直していない範囲
	std::map<std::string, std::int64_t> retry_after_;	//チャンネル → 次に届ける時刻
};

} // namespace concordia::discussion
