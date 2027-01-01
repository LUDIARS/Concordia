// Domain: custom-frontend
#include "custom_frontend/config.hpp"

#include <lapilli/http/server.hpp>

#include <stdexcept>

namespace concordia::custom_frontend {

std::expected<std::optional<FrontConfig>, std::string> read_front_config(const config::Env& env) {
	const auto address = env.get("CONCORDIA_FRONT_URL");
	const auto port_text = env.get("CONCORDIA_FRONT_PORT");
	if (!address && !port_text) return std::nullopt;
	const auto url = worker_gate::parse_gate_url(address.value_or(""));
	if (!url) return std::unexpected("CONCORDIA_FRONT_URL は、道の付かない https:// の URL");
	int port = 0;
	try {
		port = lapilli::http::resolve_port(port_text, 0, "CONCORDIA_FRONT_PORT");
	} catch (const std::invalid_argument&) {
		port = 0;
	}
	if (port == 0) return std::unexpected("CONCORDIA_FRONT_PORT は 1 から 65535 の数");
	return FrontConfig{.url = *url, .port = static_cast<std::uint16_t>(port)};
}

} // namespace concordia::custom_frontend
