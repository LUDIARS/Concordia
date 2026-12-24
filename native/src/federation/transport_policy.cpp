// Domain: federation
#include "federation/transport_policy.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>

#include <array>
#include <optional>
#include <regex>

namespace concordia::federation {

namespace {

//"a.b.c.d" (各 1〜3 桁) を 4 つの数に。範囲は見ない
std::optional<std::array<int, 4>> ipv4_octets(std::string_view host) {
	static const std::regex re(R"(^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$)");
	std::match_results<std::string_view::const_iterator> m;
	if (!std::regex_match(host.begin(), host.end(), m, re)) return std::nullopt;
	std::array<int, 4> out{};
	for (std::size_t i = 0; i < 4; ++i) out[i] = shared::require_integer<int>(m[i + 1].str());
	return out;
}

bool is_tailnet_ipv4(std::string_view host) {
	const auto octets = ipv4_octets(host);
	if (!octets) return false;
	for (int n : *octets) {
		if (n > 255) return false;
	}
	return (*octets)[0] == 100 && (*octets)[1] >= 64 && (*octets)[1] <= 127;
}

bool is_tailnet_ipv6(std::string_view host) {
	static const std::regex re("^fd7a:115c:a1e0(:|$)", std::regex::icase);
	return std::regex_search(host.begin(), host.end(), re);
}

} // namespace

std::string normalize_address(std::string_view address) {
	std::string bare = lapilli::text::js_trim(address);
	if (!bare.empty() && bare.front() == '[') bare.erase(0, 1);
	if (!bare.empty() && bare.back() == ']') bare.pop_back();
	static const std::regex mapped(R"(^::ffff:(\d{1,3}(?:\.\d{1,3}){3})$)", std::regex::icase);
	std::smatch m;
	if (std::regex_match(bare, m, mapped)) return m[1].str();
	return bare;
}

bool is_loopback_address(std::string_view address) {
	const std::string host = lapilli::text::ascii_lower(normalize_address(address));
	if (host == "::1" || host == "localhost") return true;
	static const std::regex re(R"(^127\.\d{1,3}\.\d{1,3}\.\d{1,3}$)");
	return std::regex_match(host, re);
}

bool is_tailnet_address(std::string_view address) {
	const std::string host = normalize_address(address);
	return is_tailnet_ipv4(host) || is_tailnet_ipv6(host);
}

bool is_allowed_federation_remote(std::string_view remote_address) {
	if (remote_address.empty()) return false;
	return is_loopback_address(remote_address) || is_tailnet_address(remote_address);
}

} // namespace concordia::federation
