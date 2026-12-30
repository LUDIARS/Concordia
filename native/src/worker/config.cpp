// Domain: execution-worker
#include "worker/config.hpp"

#include "chain/run_relay_contract.hpp"
#include "worker/door.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <utility>

namespace concordia::worker {

namespace {

constexpr std::size_t kMinCredential = 32;

using Route = std::variant<Identity, Config::Tailnet>;

std::expected<Route, std::string> read_gate(const config::Env& env) {
	const auto path = read_identity_path(env);
	if (!path) return std::unexpected(path.error());
	auto identity = read_identity_file(*path);
	if (!identity) return std::unexpected("CONCORDIA_WORKER_IDENTITY_PATH: " + identity.error());
	return Route(std::move(*identity));
}

std::expected<Route, std::string> read_tailnet(const config::Env& env, const std::optional<std::string>& key) {
	Config::Tailnet out;
	if (auto identity = chain::read_identity(env, key, "concordia-worker", out.link); !identity) return std::unexpected(std::move(identity.error()));
	out.link.own_service = env.get("CONCORDIA_WORKER_NAME").value_or("");
	if (!chain::is_worker_name(out.link.own_service)) return std::unexpected("CONCORDIA_WORKER_NAME は concordia_worker_ で始まる、小文字の英数字と下線の名前 (50 文字まで)");
	out.control.url = env.get("CONCORDIA_WORKER_CONTROL_URL").value_or("");
	out.control.remote_only = true;
	const auto url = lapilli::url::parse(out.control.url);
	if (!url || url->protocol != "wss:") return std::unexpected("CONCORDIA_WORKER_CONTROL_URL は wss:// の URL");
	return Route(std::move(out));
}

} // namespace

std::string Config::settings_hash() const {
	lapilli::Json out{{"worker", name}, {"endpoint", endpoint}};
	if (const auto* identity = std::get_if<Identity>(&route)) {
		out["control"] = identity->control.base;
		out["key"] = worker_gate::key_fingerprint(identity->key.public_key());
	} else {
		const auto& tailnet = std::get<Tailnet>(route);
		out["control"] = tailnet.control.url;
		out["cernere"] = tailnet.link.cernere.url;
		out["cernereKeys"] = tailnet.link.cernere_keys;
	}
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(out));
}

std::expected<std::string, std::string> read_identity_path(const config::Env& env) {
	auto path = env.get("CONCORDIA_WORKER_IDENTITY_PATH").value_or("");
	if (!lapilli::fs::from_utf8(path).is_absolute()) return std::unexpected("CONCORDIA_WORKER_IDENTITY_PATH は絶対パスで書く");
	return path;
}

std::expected<std::string, std::string> read_endpoint(const config::Env& env) {
	auto endpoint = env.get("CONCORDIA_WORKER_ENDPOINT").value_or("");
	if (const auto problem = endpoint_problem(endpoint); !problem.empty()) return std::unexpected("CONCORDIA_WORKER_ENDPOINT は、" + problem);
	return endpoint;
}

std::expected<Config, std::string> read_config(const config::Env& env, const chain::SecretReader& take_secret) {
	//断るときも、置いてある秘密は環境に残さない
	const auto key = take_secret("CONCORDIA_SERVICE_LINK_KEY");
	auto credential = take_secret("CONCORDIA_WORKER_EXCHANGE_CREDENTIAL");
	const bool gate = env.get("CONCORDIA_WORKER_IDENTITY_PATH").has_value();
	const bool tailnet = env.get("CONCORDIA_WORKER_CONTROL_URL").has_value();
	if (gate == tailnet) return std::unexpected("CONCORDIA_WORKER_CONTROL_URL (Tailscale の道) と CONCORDIA_WORKER_IDENTITY_PATH (公開の道) は、どちらか片方だけを書く");
	const auto name = env.get("CONCORDIA_WORKER_NAME");
	auto route = gate ? read_gate(env) : read_tailnet(env, key);
	if (!route) return std::unexpected(std::move(route.error()));
	Config out{.name = {}, .route = std::move(*route), .endpoint = {}, .state_path = {}, .exchange_credential = {}, .report_state = false, .report_revisor = false, .local_link = {}};
	out.name = gate ? std::get<Identity>(out.route).node : std::get<Config::Tailnet>(out.route).link.own_service;
	if (name && *name != out.name) return std::unexpected("CONCORDIA_WORKER_NAME が、身元の名前と違う");
	auto endpoint = read_endpoint(env);
	if (!endpoint) return std::unexpected(std::move(endpoint.error()));
	out.endpoint = std::move(*endpoint);
	out.state_path = env.get("CONCORDIA_WORKER_STATE_PATH").value_or("");
	if (!lapilli::fs::from_utf8(out.state_path).is_absolute()) return std::unexpected("CONCORDIA_WORKER_STATE_PATH は絶対パスで書く");
	if (!credential || credential->size() < kMinCredential) return std::unexpected("CONCORDIA_WORKER_EXCHANGE_CREDENTIAL には、起動先を登録したときに 1 度だけ返る資格を入れる");
	out.exchange_credential = std::move(*credential);
	for (const auto& [flag, on] : {std::pair{"CONCORDIA_WORKER_STATE", &out.report_state}, std::pair{"CONCORDIA_WORKER_REVISOR", &out.report_revisor}}) {
		const auto value = env.get(flag).value_or("0");
		if (value != "1" && value != "0") return std::unexpected(std::string(flag) + " は 1 か 0");
		*on = value == "1";
	}
	if (out.report_revisor && !out.report_state) return std::unexpected("CONCORDIA_WORKER_REVISOR=1 には CONCORDIA_WORKER_STATE=1 が要る");
	if (out.report_revisor && gate) {
		if (auto identity = chain::read_identity(env, key, "CONCORDIA_WORKER_REVISOR=1", out.local_link.emplace()); !identity) return std::unexpected(std::move(identity.error()));
		out.local_link->own_service = out.name;
	}
	return out;
}

} // namespace concordia::worker
