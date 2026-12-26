// Domain: service-chain
#include "chain/link_config.hpp"

#include "ana/contract/primitives.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <cstddef>
#include <utility>

namespace concordia::chain {

namespace {

constexpr std::size_t kMaxKeys = 2;

std::set<std::string> split_keys(std::string_view text) {
	std::set<std::string> out;
	while (true) {
		const auto comma = text.find(',');
		if (const auto item = config::trim(text.substr(0, comma)); !item.empty()) out.insert(item);
		if (comma == std::string_view::npos) return out;
		text.remove_prefix(comma + 1);
	}
}

} // namespace

std::expected<std::optional<LinkConfig>, std::string> read_link_config(const config::Env& env, const SecretReader& take_secret) {
	//閉じていても、置いてある鍵は子プロセスに渡さない
	const auto key = take_secret("CONCORDIA_SERVICE_LINK_KEY");
	const auto flag = env.get("CONCORDIA_SERVICE_LINK");
	if (!flag || *flag == "0") return std::nullopt;
	if (*flag != "1") return std::unexpected("CONCORDIA_SERVICE_LINK は 1 か 0");
	LinkConfig out;
	if (!key || key->empty()) return std::unexpected("CONCORDIA_SERVICE_LINK=1 には CONCORDIA_SERVICE_LINK_KEY が要る");
	out.private_key_pem = *key;
	auto& cernere = out.credentials;
	for (const auto& [name, target] : {std::pair{"CERNERE_URL", &cernere.cernere_url}, std::pair{"CONCORDIA_CERNERE_CLIENT_ID", &cernere.client_id},
			 std::pair{"CONCORDIA_CERNERE_CLIENT_SECRET", &cernere.client_secret}}) {
		*target = env.get(name).value_or("");
		if (target->empty()) return std::unexpected("CONCORDIA_SERVICE_LINK=1 には " + std::string(name) + " が要る");
	}
	const auto issuer = lapilli::url::parse(cernere.cernere_url);
	if (!issuer || (issuer->protocol != "https:" && issuer->protocol != "http:")) return std::unexpected("CERNERE_URL は http(s) の URL にする");
	while (cernere.cernere_url.ends_with('/')) cernere.cernere_url.pop_back();
	out.tenant = env.get("CONCORDIA_SERVICE_LINK_TENANT").value_or("");
	if (!ana::is_id(out.tenant)) return std::unexpected("CONCORDIA_SERVICE_LINK_TENANT は英数字と . _ - の 96 文字まで");
	out.project = env.get("CONCORDIA_SERVICE_LINK_PROJECT").value_or(out.project);
	if (!ana::is_id(out.project)) return std::unexpected("CONCORDIA_SERVICE_LINK_PROJECT は英数字と . _ - の 96 文字まで");
	out.excubitor_keys = split_keys(env.get("CONCORDIA_SERVICE_LINK_EXCUBITOR_KEYS").value_or(""));
	if (out.excubitor_keys.empty() || out.excubitor_keys.size() > kMaxKeys) {
		return std::unexpected("CONCORDIA_SERVICE_LINK_EXCUBITOR_KEYS には公開鍵の指紋を 1 つか 2 つ書く");
	}
	for (const auto& item : out.excubitor_keys) {
		if (!ana::is_hash(item)) return std::unexpected("CONCORDIA_SERVICE_LINK_EXCUBITOR_KEYS は SHA-256 の小文字の hex 64 桁");
	}
	out.excubitor_url = env.get("CONCORDIA_SERVICE_LINK_EXCUBITOR_URL").value_or("");
	if (!out.excubitor_url.empty()) {
		const auto url = lapilli::url::parse(out.excubitor_url);
		if (!url || url->protocol != "wss:") return std::unexpected("CONCORDIA_SERVICE_LINK_EXCUBITOR_URL は wss:// の URL");
	}
	return out;
}

} // namespace concordia::chain
