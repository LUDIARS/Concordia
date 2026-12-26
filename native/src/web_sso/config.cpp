// Domain: web-access
#include "web_sso/config.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <vector>

namespace concordia::web_sso {

std::optional<WebSsoConfig> read_web_sso_config(const config::Env& env) {
	const std::string public_host = lapilli::text::ascii_lower(env.get("CONCORDIA_WEB_PUBLIC_HOST").value_or(""));
	if (public_host.empty()) return std::nullopt;
	for (const char c : public_host) {
		const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
		if (!ok) throw WebSsoConfigError("CONCORDIA_WEB_PUBLIC_HOST はホスト名だけを書く (スキーム・ポート・パスは付けない)");
	}
	std::vector<std::string> missing;
	const auto read = [&](const char* name) {
		auto value = env.get(name).value_or("");
		if (value.empty()) missing.emplace_back(name);
		return value;
	};
	WebSsoConfig config;
	config.public_host = public_host;
	std::string cernere_url = read("CERNERE_URL");
	config.project_key = read("CONCORDIA_CERNERE_PROJECT_KEY");
	config.client_id = read("CONCORDIA_CERNERE_CLIENT_ID");
	config.client_secret = read("CONCORDIA_CERNERE_CLIENT_SECRET");
	if (!missing.empty()) {
		std::string names;
		for (const auto& name : missing) names += (names.empty() ? "" : ", ") + name;
		throw WebSsoConfigError("公開ホストを有効にするには " + names + " が要る");
	}
	const auto parsed = lapilli::url::parse(cernere_url);
	if (!parsed) throw WebSsoConfigError("CERNERE_URL が URL として読めない");
	if (parsed->protocol != "https:" && parsed->protocol != "http:") throw WebSsoConfigError("CERNERE_URL は http(s) の URL にする");
	while (!cernere_url.empty() && cernere_url.back() == '/') cernere_url.pop_back();
	config.cernere_url = std::move(cernere_url);
	return config;
}

} // namespace concordia::web_sso
