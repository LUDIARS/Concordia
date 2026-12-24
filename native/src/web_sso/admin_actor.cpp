// Domain: web-access
#include "web_sso/admin_actor.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::web_sso {

AdminActor decide_admin_actor(const std::optional<std::string>& presented, const std::optional<std::string>& configured) {
	if (!configured || configured->empty()) return AdminActor::NotConfigured;
	if (!presented || presented->empty()) return AdminActor::Missing;
	return lapilli::crypto::constant_time_equal(lapilli::crypto::sha256_raw(*presented), lapilli::crypto::sha256_raw(*configured))
		? AdminActor::Allowed
		: AdminActor::Mismatch;
}

} // namespace concordia::web_sso
