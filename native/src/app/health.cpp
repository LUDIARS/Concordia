// Domain: runtime-orchestration
#include "app/health.hpp"

#include <lapilli/text.hpp>

namespace concordia::app {

std::string running_version(const std::function<std::optional<std::string>(const char*)>& env) {
	const auto given = env("EXCUBITOR_SERVICE_VERSION");
	auto version = given ? lapilli::text::js_trim(*given) : std::string();
	return version.empty() ? std::string(kUnknownVersion) : version;
}

lapilli::Json liveness_json(const std::string& version) {
	lapilli::Json out = lapilli::Json::object();
	out["ok"] = true;
	out["service"] = kServiceCode;
	out["version"] = version;
	return out;
}

lapilli::Json health_json(const config::ModeDecision& mode, std::size_t hub_services, const std::string& version) {
	lapilli::Json out = lapilli::Json::object();
	out["ok"] = true;
	out["service"] = kServiceCode;
	out["runtime"] = "native";
	out["version"] = version;
	out["mode"] = config::mode_name(mode.mode);
	out["hubServices"] = hub_services;
	return out;
}

bool is_loopback_host(const std::string& host) {
	if (host == "localhost" || host == "::1" || host == "[::1]") return true;
	//127.0.0.0/8
	if (host.rfind("127.", 0) != 0) return false;
	int dots = 0;
	int octet = -1;
	for (std::size_t i = 0; i <= host.size(); ++i) {
		if (i == host.size() || host[i] == '.') {
			if (octet < 0 || octet > 255) return false;
			if (i < host.size()) ++dots;
			octet = -1;
			continue;
		}
		if (host[i] < '0' || host[i] > '9') return false;
		octet = (octet < 0 ? 0 : octet * 10) + (host[i] - '0');
		if (octet > 255) return false;
	}
	return dots == 3;
}

} // namespace concordia::app
