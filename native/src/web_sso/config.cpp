// Domain: web-access
#include "web_sso/config.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <vector>

namespace concordia::web_sso {

namespace {
constexpr std::array kCredentials = {"CONCORDIA_CERNERE_PROJECT_KEY", "CONCORDIA_CERNERE_CLIENT_ID", "CONCORDIA_CERNERE_CLIENT_SECRET"};
bool is_this_pc(const std::string& host) { return host == "localhost" || host == "::1" || host.starts_with("127."); }
} // namespace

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
	config.auto_link = std::ranges::none_of(kCredentials, [&env](const char* name) { return env.get(name).has_value(); });
	if (!config.auto_link) {
		config.project_key = read(kCredentials[0]);
		config.client_id = read(kCredentials[1]);
		config.client_secret = read(kCredentials[2]);
	}
	if (!missing.empty()) {
		std::string names;
		for (const auto& name : missing) names += (names.empty() ? "" : ", ") + name;
		throw WebSsoConfigError("公開ホストを有効にするには " + names + " が要る");
	}
	const auto parsed = lapilli::url::parse(cernere_url);
	if (!parsed) throw WebSsoConfigError("CERNERE_URL が URL として読めない");
	if (parsed->protocol != "https:" && parsed->protocol != "http:") throw WebSsoConfigError("CERNERE_URL は http(s) の URL にする");
	//鍵がこの経路を流れるので、ほかの PC へは暗号化した接続だけ
	if (config.auto_link && parsed->protocol == "http:" && !is_this_pc(parsed->bare_hostname())) {
		throw WebSsoConfigError("Cernere に自動でつなぐときの CERNERE_URL は https にする (同じ PC の Cernere だけは http でもよい)");
	}
	while (!cernere_url.empty() && cernere_url.back() == '/') cernere_url.pop_back();
	config.cernere_url = std::move(cernere_url);
	return config;
}

} // namespace concordia::web_sso
