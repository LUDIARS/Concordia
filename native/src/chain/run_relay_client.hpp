// Domain: service-chain
// ワーカーの側: 台帳の口への要求を、管制の Cc へ取り次ぐ (run_relay_contract.hpp)。送り直しはしない (資格の取り直しの 1 回を除く)。
#pragma once
#include "chain/run_relay_contract.hpp"
#include "chain/single_call.hpp"
#include "http/worker_routes.hpp"

#include <memory>
#include <string>

namespace concordia::chain {

//Thread-safety: thread-safe。答えが来るまで待つので、I/O の糸からは呼ばない
class RunRelayClient final : public http::WorkerControl {
public:
	RunRelayClient(const std::shared_ptr<ServiceLink>& link, const PeerPlace& control);

	http::ControlAnswer launcher(session_runs::LauncherCall call, const std::string& site, const std::string& token, const std::string& body) override;
	http::ControlAnswer attempt(session_runs::AttemptCall call, const std::string& proof, const std::string& body) override;
	//いま管制とつながっているか
	[[nodiscard]] bool connected() const { return peer_.route().has_value(); }

private:
	[[nodiscard]] http::ControlAnswer ask(std::uint16_t operation, const lapilli::Json& params) const;

	SingleCaller caller_;
	celeritas::Peer peer_;
};

} // namespace concordia::chain
