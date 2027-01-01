// Domain: web-access
#include "web_sso/policy.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace concordia::web_sso {

namespace {
constexpr std::array<std::string_view, 3> kTunnelHeaders = {"cf-ray", "cf-connecting-ip", "cf-access-jwt-assertion"};
}

std::string host_without_port(const std::optional<std::string>& host) {
	const std::string value = lapilli::text::ascii_lower(lapilli::text::js_trim(host.value_or("")));
	if (!value.empty() && value.front() == '[') {
		const auto end = value.find(']');
		return end == std::string::npos ? value : value.substr(0, end + 1);
	}
	const auto colon = value.find(':');
	return colon == std::string::npos ? value : value.substr(0, colon);
}

bool is_public_request(std::string_view public_host, const HeaderReader& header) {
	if (host_without_port(header("host")) == public_host) return true;
	return has_tunnel_headers(header);
}

bool has_tunnel_headers(const HeaderReader& header) {
	return std::any_of(kTunnelHeaders.begin(), kTunnelHeaders.end(), [&](std::string_view name) {
		const auto value = header(name);
		return value && !lapilli::text::js_trim(*value).empty();
	});
}

bool role_allowed(std::string_view role) { return role == "owner" || role == "admin"; }

std::string read_sso_cookie(const std::optional<std::string>& cookie_header) { return read_cookie(kSsoCookie, cookie_header); }

std::string read_cookie(std::string_view name, const std::optional<std::string>& cookie_header) {
	if (!cookie_header || cookie_header->empty()) return "";
	const std::string& text = *cookie_header;
	std::size_t start = 0;
	while (start <= text.size()) {
		auto end = text.find(';', start);
		if (end == std::string::npos) end = text.size();
		const std::string_view part(text.data() + start, end - start);
		start = end + 1;
		const auto eq = part.find('=');
		if (eq == std::string_view::npos) continue;
		if (lapilli::text::js_trim(part.substr(0, eq)) != name) continue;
		const auto decoded = lapilli::url::decode_uri_component(lapilli::text::js_trim(part.substr(eq + 1)));
		return decoded.value_or("");
	}
	return "";
}

std::string sso_cookie(std::string_view token, double max_age_seconds) {
	double max_age = std::floor(max_age_seconds);
	if (!(max_age > 0)) max_age = 0;
	return std::string(kSsoCookie) + "=" + lapilli::url::encode_uri_component(token) + "; Path=/; Max-Age=" +
		std::to_string(static_cast<std::int64_t>(max_age)) + "; Secure; HttpOnly; SameSite=Lax";
}

std::string clear_sso_cookie() { return std::string(kSsoCookie) + "=; Path=/; Max-Age=0; Secure; HttpOnly; SameSite=Lax"; }

} // namespace concordia::web_sso
