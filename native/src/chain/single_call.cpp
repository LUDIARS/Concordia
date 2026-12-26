// Domain: service-chain
#include "chain/single_call.hpp"

#include "chain/json_bridge.hpp"

#include <portus/cbor.hpp>

#include <utility>

namespace concordia::chain {

SingleCaller::SingleCaller(std::shared_ptr<ServiceLink> link, SinglePeer peer, const PeerPlace& place)
	: link_(std::move(link)), service_(peer), peer_(link_->peer(peer.service, place)) {}

bool SingleCaller::carries(const lapilli::Json& params) { return portus::cbor_encode(to_portus(params)).bytes.has_value(); }

celeritas::Answer SingleCaller::call(std::uint16_t operation, const lapilli::Json& params, std::chrono::milliseconds wait) const {
	const auto body = portus::cbor_encode(to_portus(params)).bytes;
	if (!body) return {.lost = celeritas::Lost::NotSent, .reason = "the request cannot be encoded"};
	for (bool renewed = false;; renewed = true) {
		auto auth = link_->service_auth(service_.service);
		if (auth.empty()) return {.lost = celeritas::Lost::NotSent, .reason = "no credential for this service"};
		auto answer = peer_.call({.operation = operation, .contract_version = service_.contract_version, .service_auth = std::move(auth), .subject_auth = {}, .params = *body}, wait);
		if (!answer.refused || answer.refused->code != service_.unauthenticated) return answer;
		link_->forget_auth(service_.service);
		if (renewed) return answer;
	}
}

} // namespace concordia::chain
