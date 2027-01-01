// Domain: execution-worker
#include "worker/config.hpp"

#include "chain/run_relay_contract.hpp"
#include "discussion/notion.hpp"
#include "knowledge/fetch.hpp"
#include "worker/door.hpp"
#include "worker/revisor_reader.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <utility>

namespace concordia::worker {

namespace {

constexpr std::size_t kMinCredential = 32;

using Route = std::variant<GatePlace, Config::Tailnet>;

std::expected<std::string, std::string> read_name(const config::Env& env) {
	auto name = env.get("CONCORDIA_WORKER_NAME").value_or("");
	if (!chain::is_worker_name(name)) return std::unexpected("CONCORDIA_WORKER_NAME は concordia_worker_ で始まる、小文字の英数字と下線の名前 (50 文字まで)");
	return name;
}

std::expected<GatePlace, std::string> read_gate(const config::Env& env, const std::optional<std::string>& token) {
	auto name = read_name(env);
	if (!name) return std::unexpected(std::move(name.error()));
	const auto control = worker_gate::parse_gate_url(env.get("CONCORDIA_WORKER_CONTROL_URL").value_or(""));
	if (!control) return std::unexpected("CONCORDIA_WORKER_CONTROL_URL は、公開の道なら道の付かない https:// の URL、Tailscale の道なら wss:// の URL");
	if (!token || !worker_gate::is_token(*token)) return std::unexpected("CONCORDIA_WORKER_TOKEN には、管制の画面で出したトークンを入れる");
	return GatePlace{.control = *control, .worker = std::move(*name), .token = *token};
}

std::expected<Route, std::string> read_tailnet(const config::Env& env, const std::optional<std::string>& key) {
	Config::Tailnet out;
	if (auto identity = chain::read_identity(env, key, "concordia-worker", out.link); !identity) return std::unexpected(std::move(identity.error()));
	auto name = read_name(env);
	if (!name) return std::unexpected(std::move(name.error()));
	out.link.own_service = std::move(*name);
	out.control.url = env.get("CONCORDIA_WORKER_CONTROL_URL").value_or("");
	out.control.remote_only = true;
	return Route(std::move(out));
}

} // namespace

std::string Config::settings_hash() const {
	lapilli::Json out{{"worker", name}, {"endpoint", endpoint}};
	if (const auto* place = std::get_if<GatePlace>(&route)) {
		out["control"] = place->control.base;	//トークンの入れ替えは、設定の変更と数えない
	} else {
		const auto& tailnet = std::get<Tailnet>(route);
		out["control"] = tailnet.control.url;
		out["cernere"] = tailnet.link.cernere.url;
		out["cernereKeys"] = tailnet.link.cernere_keys;
	}
	//読む物を決めた時だけ足す (決めていないワーカーの印は変わらない)。トークンは有無だけ
	if (reads.any()) out["reads"] = lapilli::Json{{"git", reads.git_roots}, {"discussion", !reads.discussion_token.empty()}, {"knowledge", !reads.knowledge_token.empty()}};
	if (!revisor_token.empty()) out["reviews"] = true;
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(out));
}

namespace {

bool read_target_credentials(const std::string& text, std::map<std::string, std::string>& out) {
	for (std::size_t start = 0; start <= text.size();) {
		const auto end = std::min(text.find(',', start), text.size());
		const auto one = text.substr(start, end - start);
		const auto split = one.find('=');
		if (split == std::string::npos || split == 0 || one.size() - split - 1 < kMinCredential) return false;
		if (!out.emplace(one.substr(0, split), one.substr(split + 1)).second) return false;
		start = end + 1;
	}
	return true;
}

bool read_roots(const std::string& text, std::vector<std::string>& out) {
	for (const auto& one : lapilli::text::split(text, ';')) {
		const auto root = config::trim(one);
		if (root.empty()) continue;
		const auto path = lapilli::fs::from_utf8(root);
		//ドライブや / そのものは広すぎる
		if (!path.is_absolute() || path.lexically_normal() == path.root_path()) return false;
		out.push_back(root);
	}
	return true;
}

} // namespace

std::expected<GatePlace, std::string> read_gate_place(const config::Env& env, const chain::SecretReader& take_secret) { return read_gate(env, take_secret("CONCORDIA_WORKER_TOKEN")); }

std::expected<std::string, std::string> read_endpoint(const config::Env& env) {
	auto endpoint = env.get("CONCORDIA_WORKER_ENDPOINT").value_or("");
	if (const auto problem = endpoint_problem(endpoint); !problem.empty()) return std::unexpected("CONCORDIA_WORKER_ENDPOINT は、" + problem);
	return endpoint;
}

std::expected<Config, std::string> read_config(const config::Env& env, const chain::SecretReader& take_secret) {
	//断るときも、置いてある秘密は環境に残さない
	const auto key = take_secret("CONCORDIA_SERVICE_LINK_KEY");
	auto credential = take_secret("CONCORDIA_WORKER_EXCHANGE_CREDENTIAL");
	const auto targets = take_secret("CONCORDIA_WORKER_TARGET_CREDENTIALS");
	const auto token = take_secret("CONCORDIA_WORKER_TOKEN");
	auto revisor_token = take_secret("CONCORDIA_WORKER_REVISOR_TOKEN");
	ReadPlaces reads;
	reads.discussion_token = take_secret(discussion::kNotionTokenEnv).value_or("");
	reads.knowledge_token = take_secret(knowledge::kNotionTokenEnv).value_or("");
	const bool gate = !env.get("CONCORDIA_WORKER_CONTROL_URL").value_or("").starts_with("wss://");
	auto route = gate ? read_gate(env, token).transform([](GatePlace&& place) { return Route(std::move(place)); }) : read_tailnet(env, key);
	if (!route) return std::unexpected(std::move(route.error()));
	Config out{.name = {}, .route = std::move(*route), .endpoint = {}, .state_path = {}, .exchange_credential = {}, .target_credentials = {}, .report_state = false, .revisor_url = {}, .revisor_token = {}, .reads = std::move(reads)};
	out.name = gate ? std::get<GatePlace>(out.route).worker : std::get<Config::Tailnet>(out.route).link.own_service;
	auto endpoint = read_endpoint(env);
	if (!endpoint) return std::unexpected(std::move(endpoint.error()));
	out.endpoint = std::move(*endpoint);
	out.state_path = env.get("CONCORDIA_WORKER_STATE_PATH").value_or("");
	if (!lapilli::fs::from_utf8(out.state_path).is_absolute()) return std::unexpected("CONCORDIA_WORKER_STATE_PATH は絶対パスで書く");
	if (!credential || credential->size() < kMinCredential) return std::unexpected("CONCORDIA_WORKER_EXCHANGE_CREDENTIAL には、起動先を登録したときに 1 度だけ返る資格を入れる");
	out.exchange_credential = std::move(*credential);
	if (targets && !read_target_credentials(*targets, out.target_credentials)) return std::unexpected("CONCORDIA_WORKER_TARGET_CREDENTIALS は、起動先=資格 を , でつないで書く");
	const auto state = env.get("CONCORDIA_WORKER_STATE").value_or("0");
	if (state != "1" && state != "0") return std::unexpected("CONCORDIA_WORKER_STATE は 1 か 0");
	out.report_state = state == "1";
	if (const auto url = env.get("CONCORDIA_WORKER_REVISOR_URL"); url && !url->empty()) {
		auto revisor = parse_revisor_url(*url);
		if (!revisor) return std::unexpected("CONCORDIA_WORKER_REVISOR_URL は、同じ PC の http://127.0.0.1:番号 の形");
		if (!out.report_state) return std::unexpected("CONCORDIA_WORKER_REVISOR_URL には CONCORDIA_WORKER_STATE=1 が要る");
		out.revisor_url = std::move(*revisor);
	}
	if (revisor_token && !revisor_token->empty()) {
		if (out.revisor_url.empty()) return std::unexpected("CONCORDIA_WORKER_REVISOR_TOKEN には CONCORDIA_WORKER_REVISOR_URL が要る");
		if (!gate) return std::unexpected("CONCORDIA_WORKER_REVISOR_TOKEN は、公開の道 (CONCORDIA_WORKER_CONTROL_URL が https://) だけで使える");
		out.revisor_token = std::move(*revisor_token);
	}
	if (!read_roots(env.get("CONCORDIA_WORKER_GIT_ROOTS").value_or(""), out.reads.git_roots)) return std::unexpected("CONCORDIA_WORKER_GIT_ROOTS は、フォルダの絶対パスを ; でつないで書く");
	if (const auto base = env.get("CONCORDIA_WORKER_NOTION_API_BASE")) {
		//本物のトークンを、この PC の外へ送らせない
		const auto url = lapilli::url::parse(*base);
		if (!url || url->protocol != "http:" || url->hostname != "127.0.0.1" || url->port.empty() || !url->username.empty() || url->href() != *base + "/") {
			return std::unexpected("CONCORDIA_WORKER_NOTION_API_BASE は試験だけの設定で、http://127.0.0.1:番号 の形");
		}
		out.reads.notion_api = *base + "/v1/";
	}
	if (out.reads.any() && !gate) return std::unexpected("CONCORDIA_WORKER_GIT_ROOTS と CC_NOTION_TOKEN_… は、公開の道 (CONCORDIA_WORKER_CONTROL_URL が https://) だけで使える");
	return out;
}

} // namespace concordia::worker
