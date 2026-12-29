// Domain: service-chain
#include "chain/worker_config.hpp"

#include "federation/protocol.hpp"
#include "federation/transport_policy.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <stdexcept>
#include <utility>

namespace concordia::chain {

namespace {

constexpr const char* kListen = "CONCORDIA_WORKER_LISTEN";
constexpr const char* kWorkers = "CONCORDIA_WORKERS";
constexpr std::size_t kMaxWorkers = 50;
constexpr std::size_t kMaxServiceName = 64;	//接続で名乗れる長さ
constexpr std::size_t kMinCredential = 32;

bool is_worker_name(const std::string& name) {
	const std::string_view prefix = kWorkerPrefix;
	return name.starts_with(prefix) && name.size() > prefix.size() && name.size() <= kMaxServiceName &&
		name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string::npos;
}

std::optional<RemotePlace> read_place(const std::string& text) {
	const auto colon = text.rfind(':');
	if (colon == std::string::npos) return std::nullopt;
	RemotePlace out{.address = federation::normalize_address(text.substr(0, colon)), .port = 0};
	//名前は解決先を確かめられない。0.0.0.0 なども、外へ開くので認めない
	if (out.address == "localhost" || !federation::is_allowed_federation_remote(out.address)) return std::nullopt;
	try {
		out.port = static_cast<std::uint16_t>(lapilli::http::resolve_port(text.substr(colon + 1), 0, kListen));
	} catch (const std::invalid_argument&) {
		return std::nullopt;
	}
	return out.port == 0 ? std::nullopt : std::optional(std::move(out));
}

std::optional<WorkerSites> read_workers(const std::string& text) {
	const auto rows = lapilli::json::try_parse(text);
	if (!rows || !rows->is_array() || rows->empty() || rows->size() > kMaxWorkers) return std::nullopt;
	WorkerSites out;
	std::set<std::string> taken;
	for (const auto& row : *rows) {
		if (!row.is_object() || row.size() != 2 || !row.contains("service") || !row.contains("sites")) return std::nullopt;
		const auto& service = row.at("service");
		const auto& sites = row.at("sites");
		if (!service.is_string() || !is_worker_name(service.get<std::string>()) || !sites.is_array() || sites.empty()) return std::nullopt;
		std::set<std::string> served;
		for (const auto& site : sites) {
			//1 つの拠点を 2 つのワーカーに任せない
			if (!site.is_string() || !federation::is_site_id(site.get<std::string>()) || !taken.insert(site.get<std::string>()).second) return std::nullopt;
			served.insert(site.get<std::string>());
		}
		if (!out.emplace(service.get<std::string>(), std::move(served)).second) return std::nullopt;
	}
	return out;
}

} // namespace

std::expected<std::optional<WorkerListen>, std::string> read_worker_listen(const config::Env& env, config::Role role) {
	const auto listen = env.get(kListen);
	const auto workers = env.get(kWorkers);
	if (role != config::Role::control) {
		if (listen || workers) return std::unexpected("CONCORDIA_WORKER_LISTEN と CONCORDIA_WORKERS は CONCORDIA_ROLE=control のときだけ");
		return std::nullopt;
	}
	auto place = read_place(listen.value_or(""));
	if (!place) return std::unexpected("CONCORDIA_WORKER_LISTEN は、loopback か Tailscale の数字の番地と port (<番地>:<port>)");
	auto known = read_workers(workers.value_or(""));
	if (!known) return std::unexpected(R"(CONCORDIA_WORKERS は [{"service":"concordia-worker-…","sites":["…"]}]。同じ名前と同じ拠点は 1 度だけ)");
	return WorkerListen{std::move(*place), std::move(*known)};
}

std::expected<WorkerConfig, std::string> read_worker_config(const config::Env& env, const SecretReader& take_secret) {
	//断るときも、置いてある秘密は環境に残さない
	const auto key = take_secret("CONCORDIA_SERVICE_LINK_KEY");
	auto credential = take_secret("CONCORDIA_WORKER_EXCHANGE_CREDENTIAL");
	WorkerConfig out;
	if (auto identity = read_identity(env, key, "CONCORDIA_ROLE=worker", out.link); !identity) return std::unexpected(std::move(identity.error()));
	out.link.own_service = env.get("CONCORDIA_WORKER_NAME").value_or("");
	if (!is_worker_name(out.link.own_service)) return std::unexpected("CONCORDIA_WORKER_NAME は concordia-worker- で始まる、小文字の英数字とハイフンの名前 (64 文字まで)");
	out.control.url = env.get("CONCORDIA_WORKER_CONTROL_URL").value_or("");
	out.control.remote_only = true;
	const auto url = lapilli::url::parse(out.control.url);
	if (!url || url->protocol != "wss:") return std::unexpected("CONCORDIA_WORKER_CONTROL_URL は wss:// の URL");
	if (!credential || credential->size() < kMinCredential) return std::unexpected("CONCORDIA_WORKER_EXCHANGE_CREDENTIAL には、起動先を登録したときに 1 度だけ返る資格を入れる");
	out.exchange_credential = std::move(*credential);
	return out;
}

} // namespace concordia::chain
