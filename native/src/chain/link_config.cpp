// Domain: service-chain
#include "chain/link_config.hpp"

#include "ana/contract/primitives.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace concordia::chain {

namespace {

constexpr std::size_t kMaxKeys = 2;

std::vector<std::string> split_keys(std::string_view text) {
	std::vector<std::string> out;
	while (true) {
		const auto comma = text.find(',');
		if (auto item = config::trim(text.substr(0, comma)); !item.empty() && std::ranges::find(out, item) == out.end()) out.push_back(std::move(item));
		if (comma == std::string_view::npos) return out;
		text.remove_prefix(comma + 1);
	}
}

bool is_wss(const std::string& text) {
	const auto url = lapilli::url::parse(text);
	return url && url->protocol == "wss:";
}

bool is_this_pc(const std::string& text) {
	const auto url = lapilli::url::parse(text);
	return url && (url->hostname == "localhost" || url->hostname == "127.0.0.1" || url->hostname == "[::1]");
}

} // namespace

std::expected<void, std::string> read_identity(const config::Env& env, const std::optional<std::string>& private_key, std::string_view needed_by, LinkConfig& out) {
	out.private_key_pem = private_key.value_or("");
	out.client_id = env.get("CONCORDIA_CERNERE_CLIENT_ID").value_or("");
	out.client_secret = env.get("CONCORDIA_CERNERE_CLIENT_SECRET").value_or("");
	for (const auto& [name, value] : {std::pair{"CONCORDIA_SERVICE_LINK_KEY", &out.private_key_pem}, std::pair{"CONCORDIA_CERNERE_CLIENT_ID", &out.client_id},
			 std::pair{"CONCORDIA_CERNERE_CLIENT_SECRET", &out.client_secret}}) {
		if (value->empty()) return std::unexpected(std::string(needed_by) + " には " + std::string(name) + " が要る");
	}
	out.cernere_keys = split_keys(env.get("CONCORDIA_SERVICE_LINK_CERNERE_KEYS").value_or(""));
	if (out.cernere_keys.empty() || out.cernere_keys.size() > kMaxKeys) {
		return std::unexpected("CONCORDIA_SERVICE_LINK_CERNERE_KEYS には公開鍵の指紋を 1 つか 2 つ書く");
	}
	if (!std::ranges::all_of(out.cernere_keys, [](const std::string& item) { return ana::is_hash(item); })) {
		return std::unexpected("CONCORDIA_SERVICE_LINK_CERNERE_KEYS は SHA-256 の小文字の hex 64 桁");
	}
	out.cernere.url = env.get("CONCORDIA_SERVICE_LINK_CERNERE_URL").value_or("");
	if (!out.cernere.url.empty() && !is_wss(out.cernere.url)) return std::unexpected("CONCORDIA_SERVICE_LINK_CERNERE_URL は wss:// の URL");
	return {};
}

std::expected<std::optional<LinkConfig>, std::string> read_link_config(const config::Env& env, const SecretReader& take_secret) {
	//閉じていても、置いてある鍵は子プロセスに渡さない
	const auto key = take_secret("CONCORDIA_SERVICE_LINK_KEY");
	const auto flag = env.get("CONCORDIA_SERVICE_LINK");
	if (!flag || *flag == "0") return std::nullopt;
	if (*flag != "1") return std::unexpected("CONCORDIA_SERVICE_LINK は 1 か 0");
	LinkConfig out;
	if (auto identity = read_identity(env, key, "CONCORDIA_SERVICE_LINK=1", out); !identity) return std::unexpected(std::move(identity.error()));
	out.tenant = env.get("CONCORDIA_SERVICE_LINK_TENANT").value_or("");
	if (!ana::is_id(out.tenant)) return std::unexpected("CONCORDIA_SERVICE_LINK_TENANT は英数字と . _ - の 96 文字まで");
	out.project = env.get("CONCORDIA_SERVICE_LINK_PROJECT").value_or(out.project);
	if (!ana::is_id(out.project)) return std::unexpected("CONCORDIA_SERVICE_LINK_PROJECT は英数字と . _ - の 96 文字まで");
	bool revisor = false;
	bool actio = false;
	bool memoria = false;
	for (const auto& [name, on] : {std::pair{"CONCORDIA_SERVICE_LINK_REVISOR", &revisor}, std::pair{"CONCORDIA_SERVICE_LINK_ACTIO", &actio},
			 std::pair{"CONCORDIA_SERVICE_LINK_DELEGATION", &out.delegation}, std::pair{"CONCORDIA_SERVICE_LINK_COMPUTE", &out.compute},
			 std::pair{"CONCORDIA_SERVICE_LINK_MEMORIA", &memoria}}) {
		const auto value = env.get(name).value_or("0");
		if (value != "1" && value != "0") return std::unexpected(std::string(name) + " は 1 か 0");
		*on = value == "1";
	}
	if (actio) out.actio.emplace();
	if (memoria) {
		if (const auto url = env.get("CONCORDIA_MEMORIA_URL"); url && !is_this_pc(*url)) {
			return std::unexpected("CONCORDIA_SERVICE_LINK_MEMORIA=1 は、Memoria が同じ PC にあるときだけ (CONCORDIA_MEMORIA_URL の宛先が localhost)");
		}
		out.memoria.emplace();
	}
	PeerPlace revisor_place;
	for (const auto& [name, place] : {std::pair{"CONCORDIA_SERVICE_LINK_EXCUBITOR_URL", &out.excubitor},
			 std::pair{"CONCORDIA_SERVICE_LINK_REVISOR_URL", &revisor_place}}) {
		place->url = env.get(name).value_or("");
		if (!place->url.empty() && !is_wss(place->url)) return std::unexpected(std::string(name) + " は wss:// の URL");
	}
	if (out.compute && !out.excubitor.url.empty()) {
		return std::unexpected("CONCORDIA_SERVICE_LINK_COMPUTE=1 は、Excubitor が同じ PC にあるときだけ (CONCORDIA_SERVICE_LINK_EXCUBITOR_URL を書かない)");
	}
	if (revisor) out.revisor = std::move(revisor_place);
	return out;
}

} // namespace concordia::chain
