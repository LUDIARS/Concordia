// Domain: http-interface
#include "http/management_remote.hpp"

#include "http/admin_guard.hpp"
#include "http/taskflow_routes.hpp"

#include <lapilli/text.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address_v4.hpp>
#include <boost/asio/ip/host_name.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <cmath>
#include <regex>
#include <stdexcept>

#ifndef _WIN32
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#endif

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr int kMaxFailures = 5;
constexpr std::int64_t kWindowMs = 60000;
constexpr std::size_t kMaxBody = 64 * 1024;

//Tailscale が割り当てる 100.64.0.0/10
bool is_tailscale(const std::string& address) {
	boost::system::error_code error;
	const auto parsed = boost::asio::ip::make_address_v4(address, error);
	return !error && (parsed.to_uint() & 0xFFC00000U) == 0x64400000U;
}

std::string trimmed(const std::optional<std::string>& value) { return lapilli::text::js_trim(value.value_or("")); }

//Excubitor が注入した設定の cloudflareAccess
Json injected_access(const EnvRead& env) {
	const auto raw = env("EXCUBITOR_SERVICE_CONFIG_JSON").value_or("");
	if (trimmed(raw).empty()) return Json::object();
	const auto config = lapilli::json::try_parse(raw);
	if (!config) throw std::invalid_argument("EXCUBITOR_SERVICE_CONFIG_JSON is not valid JSON");
	const auto access = config->is_object() ? config->value("cloudflareAccess", Json(nullptr)) : Json(nullptr);
	return access.is_object() ? access : Json::object();
}

void read_public_access(const EnvRead& env, ManagementRemoteConfig& config) {
	static const std::regex kHostname("[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?(\\.[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?)+");
	const auto host = lapilli::text::ascii_lower(trimmed(env("CONCORDIA_MANAGEMENT_PUBLIC_HOST")));
	if (host.empty()) return;
	if (!std::regex_match(host, kHostname)) throw std::invalid_argument("CONCORDIA_MANAGEMENT_PUBLIC_HOST must be a hostname");
	const auto injected = injected_access(env);
	const auto pick = [&](const char* name, const char* key) {
		if (const auto value = env(name)) return *value;
		const auto it = injected.find(key);
		return it != injected.end() && it->is_string() ? it->get<std::string>() : std::string();
	};
	config.access = management::parse_cf_access(pick("CONCORDIA_MANAGEMENT_CF_ACCESS_TEAM_DOMAIN", "teamDomain"), pick("CONCORDIA_MANAGEMENT_CF_ACCESS_AUD", "audience"));
	config.public_host = host;
}

//Host の見出しからポートを落とす
std::string request_host(const ServerRequest& request) {
	static const std::regex kPort(":[0-9]+$");
	const auto raw = lapilli::text::ascii_lower(trimmed(request.header("host")));
	return raw.starts_with("[") ? raw : std::regex_replace(raw, kPort, "");
}

} // namespace

std::vector<std::string> local_ipv4_addresses() {
	std::vector<std::string> out;
#ifdef _WIN32
	//Windows は自分の名前を引くと全部のアダプターの住所が返る
	boost::asio::io_context io;
	boost::asio::ip::tcp::resolver resolver(io);
	boost::system::error_code error;
	for (const auto& entry : resolver.resolve(boost::asio::ip::tcp::v4(), boost::asio::ip::host_name(error), "", error)) out.push_back(entry.endpoint().address().to_string());
#else
	ifaddrs* list = nullptr;
	if (getifaddrs(&list) != 0) return out;
	for (const auto* it = list; it; it = it->ifa_next) {
		if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
		char text[INET_ADDRSTRLEN] = {};
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OS の口が返す sockaddr を読む (§C2.5)
		if (inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(it->ifa_addr)->sin_addr, text, sizeof(text))) out.emplace_back(text);
	}
	freeifaddrs(list);
#endif
	return out;
}

std::optional<ManagementRemoteConfig> read_management_remote(const EnvRead& env, const std::function<std::vector<std::string>()>& addresses) {
	if (env("CONCORDIA_MANAGEMENT_LISTEN") != "1") return std::nullopt;
	const auto port = js_number(env("CONCORDIA_MANAGEMENT_LISTEN_PORT").value_or("x"));
	if (!port || std::floor(*port) != *port || *port <= 0 || *port >= 65536) {
		throw std::invalid_argument("CONCORDIA_MANAGEMENT_LISTEN=1 requires CONCORDIA_MANAGEMENT_LISTEN_PORT (no implicit default port)");
	}
	ManagementRemoteConfig config;
	config.port = static_cast<std::uint16_t>(*port);
	read_public_access(env, config);
	if (const auto host = trimmed(env("CONCORDIA_MANAGEMENT_LISTEN_HOST")); !host.empty()) config.host = host;
	if (lapilli::text::ascii_lower(config.host) != "tailscale") return config;
	for (const auto& address : addresses()) {
		if (!is_tailscale(address)) continue;
		config.host = address;
		return config;
	}
	throw std::invalid_argument("CONCORDIA_MANAGEMENT_LISTEN_HOST=tailscale but no Tailscale (100.64.0.0/10) address was found");
}

void AuthFailureLimiter::prune(std::int64_t now) {
	std::erase_if(entries_, [&](const auto& entry) { return now - entry.second.since > kWindowMs; });
}

bool AuthFailureLimiter::limited(const std::string& remote) {
	const std::lock_guard lock(mutex_);
	prune(now_ms_());
	const auto it = entries_.find(remote);
	return it != entries_.end() && it->second.count >= kMaxFailures;
}

void AuthFailureLimiter::failed(const std::string& remote) {
	const std::lock_guard lock(mutex_);
	const auto now = now_ms_();
	prune(now);
	auto& entry = entries_.try_emplace(remote, Entry{0, now}).first->second;
	++entry.count;
}

ManagementRemoteApp::ManagementRemoteApp(management::Service& service, ManagementRemoteConfig config, management::CfAccessVerifier::FetchKeys fetch_keys,
	std::function<std::int64_t()> now_ms)
	: service_(service), config_(std::move(config)), limiter_(now_ms) {
	if (config_.access) verifier_ = std::make_unique<management::CfAccessVerifier>(*config_.access, std::move(fetch_keys), std::move(now_ms));
}

ServerResponse ManagementRemoteApp::handle(const ServerRequest& request) {
	const auto rest = path_below(request.path, "/v1/management");
	if (!rest) return error_response(404, "not_found");
	auto response = [&]() -> ServerResponse {
		if (config_.public_host && request_host(request) == *config_.public_host &&
			!(verifier_ && verifier_->verify(request.header("cf-access-jwt-assertion").value_or("")))) {
			return error_response(403, "access_required");
		}
		if (request.body.size() > kMaxBody) return error_response(413, "payload_too_large");
		const DotsGuard guard{[&] { return limiter_.limited(request.remote_address); }, [&] { limiter_.failed(request.remote_address); }};
		auto answer = handle_dots(service_, request, path_segments(*rest), guard);
		return answer ? std::move(*answer) : error_response(404, "not_found");
	}();
	response.headers.emplace_back("cache-control", "no-store");
	return response;
}

} // namespace concordia::http
