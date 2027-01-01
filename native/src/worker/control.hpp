// Domain: execution-worker
// 管制の Cc への道。ワーカーが知っているのはこの形だけで、運び方は設定で 1 つに決まる: 公開の 443 (gate_control.hpp) か、Tailscale の中の相互の証明書 (relay_control.hpp)。
// 送り直しはしない。いつ送り直すかは、頼んだ側か、預かった結果を届ける所 (desk.hpp) が決める。
//   503 control_unreachable・control_unavailable・control_refused   管制の台帳は何も変わっていない
//   504 control_no_answer                                          届いたか分からない
#pragma once
#include "chain/run_relay_contract.hpp"
#include "session_runs/calls.hpp"

#include <string>

namespace concordia::worker {

//管制が答えた status と本文 (JSON の文字列のまま)
struct ControlAnswer {
	int status = 200;
	std::string body;
};

//Thread-safety: thread-safe であること。答えが来るまで待ってよい
class Control {
public:
	virtual ~Control() = default;
	virtual ControlAnswer launcher(session_runs::LauncherCall call, const std::string& site, const std::string& token, const std::string& body) = 0;
	virtual ControlAnswer attempt(session_runs::AttemptCall call, const std::string& proof, const std::string& body) = 0;
	//預かった結果を届ける。ランナーの鍵は持っていないので、このワーカーの名前で届ける
	virtual ControlAnswer recover(const std::string& body) = 0;
	//状態の写し (State)・判定の記録 (Harness)・考える仕事 (Think)・オートループ (Loop)・審査の頼み (Review) を渡す。本文はそのまま
	virtual ControlAnswer put(chain::RelayCall call, const std::string& body) = 0;
	//いま管制とつながっているか
	[[nodiscard]] virtual bool connected() const = 0;
	//いま使っている道の名前 (様子に見せるだけ)
	[[nodiscard]] virtual std::string route() const = 0;
};

} // namespace concordia::worker
