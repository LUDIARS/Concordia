// Domain: service-hub
#include "hub/hub_config.hpp"

#include "hub/hub_status.hpp"

#include <fstream>
#include <set>
#include <sstream>

namespace concordia::hub {

using lapilli::Json;

const HubServiceConfig* HubConfig::find(std::string_view code) const {
	for (const auto& service : services) {
		if (service.code == code) return &service;
	}
	return nullptr;
}

std::string HubConfig::status_url(const HubServiceConfig& service) const {
	std::string base = service.base_url;
	while (!base.empty() && base.back() == '/') base.pop_back();
	return base + "/v1/hub/status";
}

namespace {

bool is_service_code(std::string_view code) {
	if (code.empty() || code.size() > 64) return false;
	for (const char c : code) {
		const bool allowed = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
		if (!allowed) return false;
	}
	return true;
}

bool is_env_name(std::string_view name) {
	if (name.empty()) return false;
	for (const char c : name) {
		const bool allowed = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
		if (!allowed) return false;
	}
	return !(name.front() >= '0' && name.front() <= '9');
}

std::int64_t read_ms(const Json& root, const char* key, std::int64_t fallback, std::int64_t min, std::int64_t max) {
	const auto it = root.find(key);
	if (it == root.end() || it->is_null()) return fallback;
	if (!it->is_number_integer()) throw HubConfigError(std::string(key) + " must be an integer");
	const auto value = it->get<std::int64_t>();
	if (value < min || value > max) {
		throw HubConfigError(std::string(key) + " must be between " + std::to_string(min) + " and " + std::to_string(max));
	}
	return value;
}

std::string read_string(const Json& object, const char* key, const std::string& where) {
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string() || it->get<std::string>().empty()) {
		throw HubConfigError(where + "." + key + " must be a non-empty string");
	}
	return it->get<std::string>();
}

} // namespace

HubConfig parse_hub_config(const Json& value, const SecretTaker& take_secret) {
	if (!value.is_object()) throw HubConfigError("hub config must be an object");
	HubConfig config;
	config.interval_ms = read_ms(value, "intervalMs", kDefaultIntervalMs, 1'000, 3'600'000);
	config.timeout_ms = read_ms(value, "timeoutMs", kDefaultTimeoutMs, 100, 60'000);
	const auto services = value.find("services");
	if (services == value.end() || !services->is_array()) throw HubConfigError("services must be an array");
	std::set<std::string> codes;
	for (std::size_t i = 0; i < services->size(); ++i) {
		const Json& raw = (*services)[i];
		const std::string where = "services[" + std::to_string(i) + "]";
		if (!raw.is_object()) throw HubConfigError(where + " must be an object");
		HubServiceConfig service;
		service.code = read_string(raw, "code", where);
		if (!is_service_code(service.code)) throw HubConfigError(where + ".code must be lower-case letters, digits, - or _");
		if (!codes.insert(service.code).second) throw HubConfigError(where + ".code is duplicated: " + service.code);
		service.name = raw.contains("name") ? read_string(raw, "name", where) : service.code;
		service.base_url = read_string(raw, "url", where);
		if (!is_http_url(service.base_url)) throw HubConfigError(where + ".url must be an http(s) URL");
		if (raw.contains("tokenEnv")) {
			auto env_name = read_string(raw, "tokenEnv", where);
			if (!is_env_name(env_name)) throw HubConfigError(where + ".tokenEnv must be an env variable name");
			service.token = take_secret(env_name);
			if (!service.token) throw HubConfigError(where + ".tokenEnv names an unset variable: " + env_name);
			service.token_env = std::move(env_name);
		}
		config.services.push_back(std::move(service));
	}
	return config;
}

HubConfig load_hub_config_file(const std::string& path, const SecretTaker& take_secret) {
	std::ifstream in(path, std::ios::binary);
	if (!in) throw HubConfigError("cannot read hub config: " + path);
	std::ostringstream buffer;
	buffer << in.rdbuf();
	std::string why;
	const auto parsed = lapilli::json::try_parse(buffer.str(), {}, &why);
	if (!parsed) throw HubConfigError("hub config is not JSON: " + path);
	return parse_hub_config(*parsed, take_secret);
}

} // namespace concordia::hub
