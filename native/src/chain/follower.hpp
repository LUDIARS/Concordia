// Domain: service-chain
// チェーンで答える 1 つの操作を、終わりが分かるまで追う。呼んだ糸で待つ。
//   - 応答を受け取れなかった要求を、そのまま送り直さない。ReadChain で確かめる (AIFormat service-operations.md「同じ処理の識別」)。
//     Celeritas の ChainClient は使わない: ctx に tenant と project を載せられず、再起動の後に ReadChain から始められないため
//   - 送り直すのは、相手へ送っていないと分かっている要求と、相手が同じ番号を二度動かさない操作 (resend_absent) で、
//     ReadChain に「無い」と返ったものだけ。どちらも同じ番号のまま、受け付ける期限まで
//   - 切れた後と、期限を過ぎても終わりが来ないときは、ReadChain で続きを受け取り直す
#pragma once
#include "chain/execute.hpp"
#include "chain/operation_ledger.hpp"

#include <celeritas/node.hpp>
#include <portus/chain_call.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::chain {

//追い終えた理由
enum class FollowEnd : std::uint8_t {
	finished,	//根が終端になった。call を見る
	refused,	//受け付けられなかった。何も始まっていない。refused を見る
	not_accepted,	//届かなかった。受け付ける期限も過ぎたので、この後に始まることも無い
	unknown,	//結果が分からない
	stopped,	//Concordia が止まる途中。控えは残っているので、次の起動で続ける
};

struct Followed {
	FollowEnd end = FollowEnd::unknown;
	portus::ChainCall call;
	std::optional<celeritas::Refused> refused;
};

struct FollowTiming {
	std::int64_t margin_ms = 5000;	//通信の分
	std::int64_t first_retry_ms = 500;	//続けて失敗すると倍にする
	std::int64_t longest_retry_ms = 30000;
	std::int64_t give_up_ms = 300000;	//deadline からこれを過ぎても分からなければ unknown にする
};

//何を頼む操作か。既定はサービス共通操作の Execute
struct FollowSpec {
	std::uint16_t operation = kExecute;
	std::uint16_t contract_version = kOperationsVersion;
	std::uint16_t unauthenticated = kUnauthenticated;	//この契約の、資格を断る番号
	bool resend_absent = false;	//相手が「無い」と答えたら、同じ番号で送り直してよい (受け付ける期限を持たない操作)
};

//止めたら、待っている物を全部起こす。Thread-safety: thread-safe
class StopSwitch {
public:
	//起こし方を登録する。もう止まっていれば、その場で呼ぶ。返した番号で外す
	std::uint64_t add(std::function<void()> wake);
	void remove(std::uint64_t id);
	void stop();
	[[nodiscard]] bool stopped() const;
	//間を置く。その前に止まったら (もう止まっていれば、すぐに) true
	[[nodiscard]] bool wait_for(std::chrono::milliseconds pause);

private:
	mutable std::mutex mutex_;
	std::condition_variable changed_;
	bool stopped_ = false;
	std::uint64_t next_ = 1;
	std::map<std::uint64_t, std::function<void()>> wakes_;
};

struct FollowDeps {
	celeritas::Peer peer;
	std::function<std::string()> service_auth;	//今使える資格。取れなければ空 (その回は送らず、間を置いてやり直す)
	std::function<void()> auth_refused;	//資格を断られた
	std::function<std::int64_t()> now_ms;
	std::function<void(const portus::ChainCall& call)> advanced;	//新しい行が入った。ここから戻るまで、次へ進まない (控えを書く所)
	StopSwitch* stop = nullptr;
	FollowSpec spec{};
};

//fresh なら要求を送って始める。でなければ ReadChain から始める (もう送ってあるかもしれない物の続き)
Followed follow(const OperationLedger::Operation& operation, bool fresh, const FollowDeps& deps, const FollowTiming& timing);

//初めに失敗した単位の理由。子の失敗を写しただけの物は飛ばす。無ければ nullptr
const portus::ChainProblem* first_failure(const portus::ChainCall& call);

//一度だけ答える操作を呼んで待つ。止まる途中なら lost
celeritas::Answer ask(celeritas::Outgoing request, std::chrono::milliseconds wait, const celeritas::Peer& peer, StopSwitch& stop);

} // namespace concordia::chain
