// Domain: service-status
#include "service_status/snapshot.hpp"

#include <lapilli/url.hpp>

namespace concordia::service_status {

const char* health_name(Health health) noexcept {
	switch (health) {
	case Health::up: return "up";
	case Health::down: return "down";
	case Health::unknown: return "unknown";
	case Health::unmonitored: return "unmonitored";
	}
	return "unknown";
}

std::string status_service_key(const std::string& site_id, const std::string& code) {
	return lapilli::url::encode_uri_component(site_id) + "/" + lapilli::url::encode_uri_component(code);
}

} // namespace concordia::service_status
