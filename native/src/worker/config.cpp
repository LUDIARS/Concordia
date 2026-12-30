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

} // namespace

std::string Config::settings_hash() const {
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(lapilli::Json{{"worker", link.own_service}, {"control", control.url}, {"cernere", link.cernere.url}, {"cernereKeys", link.cernere_keys}, {"endpoint", endpoint}}));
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
	Config out;
	if (auto identity = chain::read_identity(env, key, "concordia-worker", out.link); !identity) return std::unexpected(std::move(identity.error()));
	out.link.own_service = env.get("CONCORDIA_WORKER_NAME").value_or("");
	if (!chain::is_worker_name(out.link.own_service)) return std::unexpected("CONCORDIA_WORKER_NAME は concordia-worker- で始まる、小文字の英数字とハイフンの名前 (64 文字まで)");
	auto endpoint = read_endpoint(env);
	if (!endpoint) return std::unexpected(std::move(endpoint.error()));
	out.endpoint = std::move(*endpoint);
	out.state_path = env.get("CONCORDIA_WORKER_STATE_PATH").value_or("");
	if (!lapilli::fs::from_utf8(out.state_path).is_absolute()) return std::unexpected("CONCORDIA_WORKER_STATE_PATH は絶対パスで書く");
	out.control.url = env.get("CONCORDIA_WORKER_CONTROL_URL").value_or("");
	out.control.remote_only = true;
	const auto url = lapilli::url::parse(out.control.url);
	if (!url || url->protocol != "wss:") return std::unexpected("CONCORDIA_WORKER_CONTROL_URL は wss:// の URL");
	if (!credential || credential->size() < kMinCredential) return std::unexpected("CONCORDIA_WORKER_EXCHANGE_CREDENTIAL には、起動先を登録したときに 1 度だけ返る資格を入れる");
	out.exchange_credential = std::move(*credential);
	return out;
}

} // namespace concordia::worker
