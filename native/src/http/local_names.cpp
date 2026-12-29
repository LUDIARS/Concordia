// Domain: http-interface
#include "http/local_names.hpp"

#include "web_sso/policy.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr const char* kNamesEnv = "CONCORDIA_LOCAL_HOST_NAMES";
constexpr std::size_t kMaxHostName = 253;
constexpr std::array<std::string_view, 3> kLocalSuffixes = {".localhost", ".local", ".ts.net"};

//Host の見出しの名前だけを、小文字で、終わりの点を除いて返す。名前に見えなければ空
std::string request_name(const ServerRequest& request) {
	const auto host = request.header("host");
	auto name = web_sso::host_without_port(host);
	if (name.starts_with('[')) {	//番地の後ろに続いてよいのはポートだけ
		const auto rest = lapilli::text::js_trim(*host).substr(name.size());
		return rest.empty() || (rest.front() == ':' && rest.find_first_not_of("0123456789", 1) == std::string::npos) ? name : std::string();
	}
	if (name.ends_with('.')) name.pop_back();
	return name;
}

bool is_host_name(std::string_view name) {
	if (name.empty() || name.size() > kMaxHostName || name.front() == '.' || name.back() == '.' || name.find("..") != std::string_view::npos) return false;
	return name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-.") == std::string_view::npos;
}

bool is_local_name(std::string_view name) {
	if (name.starts_with('[')) return name.ends_with(']');	//IPv6 の番地
	if (!is_host_name(name)) return false;
	if (name.find('.') == std::string_view::npos) return true;
	if (name.find_first_not_of("0123456789.") == std::string_view::npos) return true;
	return std::any_of(kLocalSuffixes.begin(), kLocalSuffixes.end(), [&](std::string_view suffix) { return name.ends_with(suffix); });
}

} // namespace

LocalNames LocalNames::read(const config::Env& env) {
	std::vector<std::string> names;
	const std::string text = env.get(kNamesEnv).value_or("");
	std::size_t start = 0;
	while (!text.empty() && start <= text.size()) {
		const auto end = std::min(text.find(',', start), text.size());
		const auto name = lapilli::text::ascii_lower(config::trim(std::string_view(text).substr(start, end - start)));
		start = end + 1;
		if (name.empty()) continue;
		if (!is_host_name(name)) throw std::invalid_argument(std::string(kNamesEnv) + " はホスト名だけをカンマで区切って書く (スキーム・ポート・パスは付けない)");
		names.push_back(name);
	}
	return LocalNames(std::move(names));
}

bool LocalNames::contains(const ServerRequest& request) const {
	if (!request.header("host")) return true;
	const auto name = request_name(request);
	return is_local_name(name) || std::find(extra_.begin(), extra_.end(), name) != extra_.end();
}

lapilli::http::Handler name_gate(NameGateOptions options, lapilli::http::Handler next) {
	auto noticed = std::make_shared<std::atomic<bool>>(false);
	return [options = std::move(options), next = std::move(next), noticed = std::move(noticed)](ServerRequest&& request, lapilli::http::Responder responder) {
		const auto header = [&request](std::string_view name) { return request.header(name); };
		const auto name = request_name(request);
		const bool public_side = web_sso::has_tunnel_headers(header) ||
			std::find(options.public_hosts.begin(), options.public_hosts.end(), name) != options.public_hosts.end();
		if (public_side || options.names.contains(request)) {
			next(std::move(request), std::move(responder));
			return;
		}
		if (options.log && !noticed->exchange(true)) {
			options.log(std::string("a request for a host name this server does not answer to was refused; list the name in ") + kNamesEnv + " if it is yours (logged once)");
		}
		auto response = ServerResponse::json(403, R"({"error":"host_not_allowed"})");
		lapilli::http::set_header(response.headers, "cache-control", "no-store");
		responder.send(std::move(response));
	};
}

} // namespace concordia::http
