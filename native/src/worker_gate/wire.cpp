// Domain: worker-gate
#include "worker_gate/wire.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

namespace concordia::worker_gate {

namespace {

constexpr std::size_t kTokenBody = 43;	//32 バイトの乱数の base64url
constexpr std::string_view kScheme = "Bearer ";

} // namespace

bool is_token(std::string_view text) {
	return text.size() == kTokenPrefix.size() + kTokenBody && text.starts_with(kTokenPrefix) &&
		text.substr(kTokenPrefix.size()).find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == std::string_view::npos;
}

std::string bearer(std::string_view token) { return std::string(kScheme) + std::string(token); }

std::optional<std::string> read_bearer(const std::optional<std::string>& header) {
	if (!header || header->size() < kScheme.size() || !lapilli::text::ascii_iequals(std::string_view(*header).substr(0, kScheme.size()), kScheme)) return std::nullopt;
	auto token = header->substr(kScheme.size());
	return is_token(token) ? std::optional(std::move(token)) : std::nullopt;
}

std::optional<GateUrl> parse_gate_url(const std::string& text) {
	const auto url = lapilli::url::parse(text);
	if (!url || !url->search.empty() || (url->pathname != "/" && !url->pathname.empty())) return std::nullopt;
	const bool here = url->bare_hostname() == "127.0.0.1" || url->bare_hostname() == "::1";
	if (url->protocol != "https:" && !(url->protocol == "http:" && here)) return std::nullopt;
	const GateUrl out{.base = url->protocol + "//" + url->host(), .host = url->host()};
	//利用者名やハッシュが付いた物は受けない
	if (text != out.base && text != out.base + "/") return std::nullopt;
	return out;
}

} // namespace concordia::worker_gate
