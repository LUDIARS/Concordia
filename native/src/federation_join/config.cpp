// Domain: federation-join
#include "federation_join/config.hpp"

#include <lapilli/http/server.hpp>

#include <stdexcept>

namespace concordia::federation_join {

namespace {

std::uint16_t port_of(const std::optional<std::string>& text, const char* name) {
	try {
		return static_cast<std::uint16_t>(lapilli::http::resolve_port(text, 0, name));
	} catch (const std::invalid_argument&) {
		return 0;
	}
}

} // namespace

std::expected<std::optional<JoinConfig>, std::string> read_join_config(const config::Env& env) {
	const auto address = env.get("CONCORDIA_FEDERATION_ENTRANCE_URL");
	const auto http = env.get("CONCORDIA_FEDERATION_ENTRANCE_PORT");
	const auto socket = env.get("CONCORDIA_FEDERATION_ENTRANCE_WS_PORT");
	if (!address && !http && !socket) return std::nullopt;
	const auto url = worker_gate::parse_gate_url(address.value_or(""));
	if (!url) return std::unexpected("CONCORDIA_FEDERATION_ENTRANCE_URL は、道の付かない https:// の URL");
	const JoinConfig out{.url = *url, .port = port_of(http, "CONCORDIA_FEDERATION_ENTRANCE_PORT"), .ws_port = port_of(socket, "CONCORDIA_FEDERATION_ENTRANCE_WS_PORT"), .organization = env.get("CONCORDIA_FEDERATION_ENTRANCE_ORG").value_or("")};
	if (out.port == 0 || out.ws_port == 0 || out.port == out.ws_port) return std::unexpected("CONCORDIA_FEDERATION_ENTRANCE_PORT と CONCORDIA_FEDERATION_ENTRANCE_WS_PORT は、1 から 65535 の違う数");
	return out;
}

} // namespace concordia::federation_join
