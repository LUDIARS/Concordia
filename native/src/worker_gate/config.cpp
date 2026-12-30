// Domain: worker-gate
#include "worker_gate/config.hpp"

#include <lapilli/http/server.hpp>

#include <stdexcept>
#include <utility>

namespace concordia::worker_gate {

std::expected<std::optional<GateConfig>, std::string> read_gate_config(const config::Env& env, const chain::SecretReader& take_secret) {
	const auto pem = take_secret("CONCORDIA_WORKER_GATE_KEY");	//断るときも、環境に残さない
	const auto address = env.get("CONCORDIA_WORKER_GATE_URL");
	const auto port_text = env.get("CONCORDIA_WORKER_GATE_PORT");
	if (!pem && !address && !port_text) return std::nullopt;
	const auto url = parse_gate_url(address.value_or(""));
	if (!url) return std::unexpected("CONCORDIA_WORKER_GATE_URL は、道の付かない https:// の URL");
	int port = 0;
	try {
		port = lapilli::http::resolve_port(port_text, 0, "CONCORDIA_WORKER_GATE_PORT");
	} catch (const std::invalid_argument&) {
		port = 0;
	}
	if (port == 0) return std::unexpected("CONCORDIA_WORKER_GATE_PORT は 1 から 65535 の数");
	auto key = PrivateKey::from_pem(pem.value_or(""));
	if (!key) return std::unexpected("CONCORDIA_WORKER_GATE_KEY には、Ed25519 の秘密鍵 (PEM) を入れる");
	return GateConfig{.url = *url, .port = static_cast<std::uint16_t>(port), .key = std::move(*key)};
}

} // namespace concordia::worker_gate
