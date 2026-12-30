// Domain: execution-worker
// 管制への道の 1 つ: Tailscale の中の wss と相互の証明書の上で、台帳の口への要求を渡す (chain/run_relay_contract.hpp)。
// 道を替えるときは、Control を実装した別の物に差し替える。送り直しはしない (資格の取り直しの 1 回を除く)。
#pragma once
#include "chain/run_relay_contract.hpp"
#include "chain/single_call.hpp"
#include "worker/control.hpp"

#include <memory>
#include <string>

namespace concordia::worker {

//Thread-safety: thread-safe。答えが来るまで待つので、I/O の糸からは呼ばない
class RelayControl final : public Control {
public:
	RelayControl(const std::shared_ptr<chain::ServiceLink>& link, const chain::PeerPlace& control);

	ControlAnswer launcher(session_runs::LauncherCall call, const std::string& site, const std::string& token, const std::string& body) override;
	ControlAnswer attempt(session_runs::AttemptCall call, const std::string& proof, const std::string& body) override;
	ControlAnswer recover(const std::string& body) override;
	ControlAnswer put(chain::RelayCall call, const std::string& body) override;
	[[nodiscard]] bool connected() const override { return peer_.route().has_value(); }
	[[nodiscard]] std::string route() const override { return "tailnet"; }

private:
	[[nodiscard]] ControlAnswer ask(std::uint16_t operation, const lapilli::Json& params) const;

	chain::SingleCaller caller_;
	celeritas::Peer peer_;
};

} // namespace concordia::worker
