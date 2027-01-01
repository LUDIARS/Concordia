// Domain: service-chain
#include "chain/run_relay_service.hpp"

#include "chain/delegation_contract.hpp"
#include "chain/json_bridge.hpp"
#include "shared/iso_time.hpp"

#include <portus/cbor.hpp>

#include <stdexcept>
#include <utility>

namespace concordia::chain {

using lapilli::Json;
using session_runs::CallAnswer;

namespace {

constexpr std::size_t kMaxSecret = 512;
constexpr std::size_t kMaxName = 200;

//番号は契約 0x0c の表 (delegation_contract.hpp) と同じ
constexpr celeritas::ContractErrors kErrors{.version_unsupported = std::to_underlying(DelegationError::version_unsupported),
	.unauthenticated = std::to_underlying(DelegationError::unauthenticated),
	.busy = std::to_underlying(DelegationError::busy),
	.unavailable = std::to_underlying(DelegationError::unavailable)};

celeritas::Refusal refusal(DelegationError error, std::string message) {
	return {.code = std::to_underlying(error), .retryable = error == DelegationError::unavailable, .message = std::move(message), .diagnostics = {}};
}

//要求の形が違う。文には項目の名前だけを書く
class BadParams : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

std::string text(const Json& params, const char* name, std::size_t max) {
	const auto it = params.find(name);
	if (it == params.end() || !it->is_string()) throw BadParams(std::string(name) + " must be a string");
	auto value = it->get<std::string>();
	if (value.size() > max) throw BadParams(std::string(name) + " is too long");
	return value;
}
void exactly(const Json& params, std::size_t count) {
	if (params.size() != count) throw BadParams("unknown field");
}

} // namespace

void RunRelayService::attach(const Desk& desk) {
	desk_ = desk;
	sites_.store(desk.sites);
	ledger_.store(desk.ledger);
}

bool RunRelayService::serves(const std::string& worker, const std::string& site) const {
	if (options_.serves) return options_.serves(worker, site);
	const auto found = options_.workers.find(worker);
	return found != options_.workers.end() && found->second.contains(site);
}

std::vector<celeritas::Operation> RunRelayService::operations() {
	std::vector<celeritas::Operation> out;
	out.push_back(operation(kRunRelayLauncher, RelayCall::Launcher));
	out.push_back(operation(kRunRelayAttempt, RelayCall::Attempt));
	out.push_back(operation(kRunRelayState, RelayCall::State));
	out.push_back(operation(kRunRelayHarness, RelayCall::Harness));
	return out;
}

celeritas::Operation RunRelayService::operation(std::uint16_t number, RelayCall call) {
	celeritas::Operation out;
	out.number = number;
	out.contract_versions = {kRunRelayVersion};
	out.errors = kErrors;
	out.handle = [this, call](celeritas::Request&& request, const celeritas::Reply& reply) {
		const auto& worker = request.caller.service;
		if (!options_.workers.contains(worker) || !options_.has_scope(worker, scope_of(call))) {
			reply.refuse(refusal(DelegationError::forbidden, std::string("the service is not a registered worker with ") + scope_of(call)));
			return;
		}
		if (ledger_.load() == nullptr) {
			reply.refuse(refusal(DelegationError::unavailable, "the ledger is not open yet"));
			return;
		}
		try {
			const auto answer = carried(call, worker, from_portus(request.params));
			auto bytes = portus::cbor_encode(to_portus(Json{{"status", answer.status}, {"body", lapilli::json::stringify(answer.body)}})).bytes;
			if (bytes) reply.finish(std::move(*bytes));
			else reply.refuse(refusal(DelegationError::unavailable, "the answer cannot be encoded"));
		} catch (const BadParams& error) {
			reply.refuse(refusal(DelegationError::invalid_argument, error.what()));
		}
	};
	return out;
}

CallAnswer RunRelayService::carried(RelayCall call, const std::string& worker, const Json& params) {
	{
		const std::lock_guard lock(mutex_);
		seen_[worker] = options_.now_ms();
	}
	try {
		switch (call) {
		case RelayCall::Launcher: return launcher(worker, params);
		case RelayCall::Attempt: return attempt(worker, params);
		case RelayCall::State:
		case RelayCall::Harness:
		case RelayCall::Think:
		case RelayCall::Loop:
		case RelayCall::Review: break;
		}
		return handed(call, worker, params);
	} catch (const BadParams&) {
		throw;
	} catch (const std::exception& error) {
		//DB か世代の控えを使えない。何も許していない。HTTP の口と同じ答えにする
		if (options_.log) options_.log(std::string("session run relay: ") + error.what());
		return session_runs::error_answer(503, "ledger_unavailable");
	}
}

CallAnswer RunRelayService::answer(RelayCall call, const std::string& worker, const Json& params) {
	if (ledger_.load() == nullptr) return session_runs::error_answer(503, "control_unavailable");
	if (!params.is_object()) return session_runs::error_answer(400, "invalid_body");
	try {
		return carried(call, worker, params);
	} catch (const BadParams&) {
		return session_runs::error_answer(400, "invalid_body");
	}
}

CallAnswer RunRelayService::handed(RelayCall call, const std::string& worker, const Json& params) {
	const auto body = text(params, "body", call == RelayCall::Think ? kThinkMaxBody : kRunRelayMaxBody);
	exactly(params, 1);
	const auto& take = call == RelayCall::State ? desk_.state : call == RelayCall::Think ? desk_.think : call == RelayCall::Loop ? desk_.loop : call == RelayCall::Review ? desk_.review : desk_.harness;
	if (take) return take(worker, body);
	return session_runs::error_answer(503, call == RelayCall::State ? "state_not_kept" : call == RelayCall::Think ? "thinking_not_open" : call == RelayCall::Loop ? "loop_not_open" : call == RelayCall::Review ? "review_not_open" : "harness_not_kept");
}

CallAnswer RunRelayService::launcher(const std::string& worker, const Json& params) {
	const auto call = session_runs::parse_launcher_call(text(params, "call", 16));
	const auto site = text(params, "site", kMaxName);
	const auto token = text(params, "token", kMaxSecret);
	const auto body = text(params, "body", kRunRelayMaxBody);
	exactly(params, 4);
	if (!call) throw BadParams("call is unknown");
	//ある PC から漏れたトークンを、別の PC から使わせない
	if (!serves(worker, site)) return session_runs::error_answer(403, "site_not_allowed");
	auto* sites = sites_.load();
	if (sites == nullptr) return session_runs::error_answer(503, "nexus_unavailable");
	if (!sites->verify_token(site, token)) return session_runs::error_answer(401, "unauthorized");
	if (!sites->allows(site, "tasks")) return session_runs::error_answer(403, "scope_not_allowed");	//申請から入り、つなぐ事だけを任せた拠点
	if (*call == session_runs::LauncherCall::Launch && !may_start()) return session_runs::error_answer(503, "waiting_for_authority");
	return session_runs::answer_launcher(*ledger_.load(), *call, site, body);
}

CallAnswer RunRelayService::attempt(const std::string& worker, const Json& params) {
	const auto name = text(params, "call", 16);
	const auto call = session_runs::parse_attempt_call(name);
	const auto proof = text(params, "proof", kMaxSecret);
	const auto body = text(params, "body", kRunRelayMaxBody);
	exactly(params, 3);
	if (name == kRunRelayRecover) return session_runs::answer_recovered(*ledger_.load(), worker, body);
	if (!call) throw BadParams("call is unknown");
	auto& ledger = *ledger_.load();
	if (*call == session_runs::AttemptCall::Claim && !proof.empty()) {
		const auto site = ledger.launcher_site_of(proof);
		if (site && !serves(worker, *site)) return session_runs::error_answer(403, "site_not_allowed");
	}
	if (*call == session_runs::AttemptCall::Claim && !may_start()) return session_runs::error_answer(503, "waiting_for_authority");
	return session_runs::answer_attempt(ledger, *call, proof, body);
}

Json RunRelayService::workers() const {
	const std::lock_guard lock(mutex_);
	Json out = Json::array();
	for (const auto& [service, sites] : options_.workers) {
		const auto seen = seen_.find(service);
		out.push_back(Json{{"service", service}, {"sites", std::vector<std::string>(sites.begin(), sites.end())}, {"lastSeenAt", seen == seen_.end() ? Json(nullptr) : Json(shared::format_iso_ms(seen->second))}});
	}
	return out;
}

} // namespace concordia::chain
