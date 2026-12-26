// Domain: service-chain
#include "chain/service_link.hpp"

#include "chain/identity.hpp"

#include <optional>
#include <utility>

namespace concordia::chain {

std::expected<std::unique_ptr<ServiceLink>, std::string> ServiceLink::start(const LinkConfig& config, std::function<void(const std::string&)> log) {
	auto identity = make_identity(config.private_key_pem, kSelfService);
	if (!identity) return std::unexpected("CONCORDIA_SERVICE_LINK_KEY を秘密鍵として読めない");
	celeritas::NodeOptions options;
	options.service = kSelfService;
	options.identity = std::move(*identity);
	options.peer_check = [keys = config.excubitor_keys](const celeritas::PeerKey& key) -> std::optional<std::string> {
		if (!keys.contains(key.sha256)) return std::nullopt;
		return kExcubitorService;
	};
	options.local = false;
	options.log = std::move(log);
	auto started = celeritas::Node::start(std::move(options));
	if (!started.node) return std::unexpected("サービス間の通信を始められない (" + std::string(celeritas::to_string(started.error)) + ")");
	return std::make_unique<ServiceLink>(std::move(started.node),
		celeritas::PeerAddress{.service = kExcubitorService, .local_name = config.excubitor_local_name, .url = config.excubitor_url});
}

ServiceLink::ServiceLink(std::unique_ptr<celeritas::Node> node, celeritas::PeerAddress excubitor)
	: node_(std::move(node)), excubitor_(std::move(excubitor)) {}
ServiceLink::~ServiceLink() { stop(); }

celeritas::Peer ServiceLink::excubitor() const { return node_->peer(excubitor_); }
void ServiceLink::stop() { node_->stop(); }

} // namespace concordia::chain
