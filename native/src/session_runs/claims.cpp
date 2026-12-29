// Domain: session-runs
// @spec クラウドのセッションで 1 回だけ動かす台帳 (C++ 版) / 5. 鍵
#include "session_runs/claims.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace concordia::session_runs {

namespace {

constexpr std::array<std::pair<RunState, std::string_view>, 10> kRunStates{{
	{RunState::Reserved, "reserved"}, {RunState::Launching, "launching"}, {RunState::Claimed, "claimed"}, {RunState::Running, "running"}, {RunState::Succeeded, "succeeded"},
	{RunState::Failed, "failed"}, {RunState::Cancelled, "cancelled"}, {RunState::Denied, "denied"}, {RunState::Expired, "expired"}, {RunState::Unknown, "unknown"}}};
constexpr std::array<std::pair<KeyState, std::string_view>, 5> kKeyStates{{
	{KeyState::Issued, "issued"}, {KeyState::Bound, "bound"}, {KeyState::Closed, "closed"}, {KeyState::Expired, "expired"}, {KeyState::Revoked, "revoked"}}};

template <class E, std::size_t N>
std::string_view name_in(const std::array<std::pair<E, std::string_view>, N>& table, E value) {
	for (const auto& [each, name] : table) {
		if (each == value) return name;
	}
	return {};
}
template <class E, std::size_t N>
std::optional<E> value_in(const std::array<std::pair<E, std::string_view>, N>& table, std::string_view text) {
	for (const auto& [each, name] : table) {
		if (name == text) return each;
	}
	return std::nullopt;
}

std::optional<Refusal> unusable_key(const Run& run) {
	if (run.key == KeyState::Expired) return Refusal::KeyExpired;
	if (run.key == KeyState::Revoked) return Refusal::KeyRevoked;
	return std::nullopt;
}

} // namespace

std::string_view name_of(RunState value) { return name_in(kRunStates, value); }
std::string_view name_of(KeyState value) { return name_in(kKeyStates, value); }
std::optional<RunState> parse_run_state(std::string_view text) { return value_in(kRunStates, text); }
std::optional<KeyState> parse_key_state(std::string_view text) { return value_in(kKeyStates, text); }

std::string_view name_of(Refusal value) {
	switch (value) {
	case Refusal::UnknownAttempt: return "unknown_attempt";
	case Refusal::StaleEpoch: return "stale_epoch";
	case Refusal::LedgerHalted: return "ledger_halted";
	case Refusal::NotAllowedHere: return "not_allowed_here";
	case Refusal::BindingMismatch: return "binding_mismatch";
	case Refusal::AlreadyLaunched: return "already_launched";
	case Refusal::NotLaunched: return "not_launched";
	case Refusal::KeyExpired: return "key_expired";
	case Refusal::KeyRevoked: return "key_revoked";
	case Refusal::AlreadyClaimed: return "already_claimed";
	case Refusal::LeaseLost: return "lease_lost";
	case Refusal::RunOver: return "run_over";
	case Refusal::ContractVersion: return "contract_version_mismatch";
	case Refusal::CapabilityMismatch: return "capability_mismatch";
	case Refusal::KeyUnavailable: return "key_unavailable";
	case Refusal::HealthNotExpected: return "health_not_expected";
	case Refusal::AlreadyFinished: return "already_finished";
	}
	return "unknown_attempt";
}

std::string derive_key(std::string_view secret, std::string_view attempt_id, std::string_view epoch, std::string_view nonce) {
	//番号・世代・乱数はどれも改行を含まない (contract の検査)
	std::string message = "cc-session-run-key/1\n";
	message.append(attempt_id).append("\n").append(epoch).append("\n").append(nonce);
	return lapilli::crypto::base64url_encode(lapilli::crypto::hmac_sha256(secret, message));
}

bool expire(Run& run, std::int64_t now) {
	if (run.state == RunState::Reserved && now >= run.launch_by) {
		run.state = RunState::Expired;
		run.key = KeyState::Expired;
		run.reason = "launch_timeout";
		return true;
	}
	if (run.state == RunState::Launching && now >= run.claim_by.value_or(0)) {
		run.state = RunState::Expired;
		run.key = KeyState::Expired;
		run.reason = "claim_timeout";
		return true;
	}
	if (run.held() && now >= run.lease_expires_at.value_or(0)) {
		//終わったのか途中なのか分からない。鍵は残し、同じ持ち主の遅れた結果を待つ
		run.state = RunState::Unknown;
		run.reason = now >= run.expires_at.value_or(0) ? "time_limit" : "lease_lost";
		return true;
	}
	return false;
}

std::optional<Refusal> launch_refusal(const Run& run, const LaunchAsk& ask, std::string_view current_epoch, std::int64_t now) {
	if (ask.ledger_epoch != current_epoch || run.epoch != current_epoch) return Refusal::StaleEpoch;
	const bool bound = ask.workflow_version == run.workflow_version && ask.service == run.service && ask.operation == run.operation && ask.profile == run.profile &&
		ask.target == run.target && ask.request_hash == run.request_hash;
	if (!bound) return Refusal::BindingMismatch;
	if (const auto unusable = unusable_key(run)) return unusable;
	if (run.state != RunState::Reserved) return run.active() ? Refusal::AlreadyLaunched : Refusal::RunOver;
	if (now >= run.launch_by) return Refusal::KeyExpired;
	return std::nullopt;
}

ClaimDecision decide_claim(const Run& run, const ClaimAsk& ask, std::string_view nonce_hash, const std::map<std::string, std::string>& requirements, std::string_view current_epoch,
	std::int64_t now) {
	if (ask.ledger_epoch != current_epoch || run.epoch != current_epoch) return {Refusal::StaleEpoch};
	if (const auto unusable = unusable_key(run)) return {unusable};
	if (run.holder_hash) {
		if (!lapilli::crypto::constant_time_equal(*run.holder_hash, nonce_hash)) return {Refusal::AlreadyClaimed};
		if (run.state == RunState::Unknown) return {Refusal::LeaseLost};
		if (!run.held()) return {Refusal::RunOver};
		if (now >= run.lease_expires_at.value_or(0)) return {Refusal::LeaseLost};
		return {std::nullopt, true};
	}
	if (run.state != RunState::Launching) return {run.active() ? Refusal::NotLaunched : Refusal::RunOver};
	if (now >= run.claim_by.value_or(0)) return {Refusal::KeyExpired};
	if (ask.contract_version != kContractVersion) return {Refusal::ContractVersion};
	const bool capable = std::all_of(requirements.begin(), requirements.end(), [&](const auto& need) {
		const auto it = ask.describe.find(need.first);
		return it != ask.describe.end() && it->second == need.second;
	});
	if (!capable) return {Refusal::CapabilityMismatch};
	return {};
}

std::optional<Refusal> report_refusal(const Run& run, const Report& report, std::string_view current_epoch, std::int64_t now) {
	if (run.epoch != current_epoch) return Refusal::StaleEpoch;
	const bool lost = run.state == RunState::Unknown && !run.resolved && !run.restored;
	if (!run.held() && !lost) return Refusal::RunOver;
	if (now >= run.expires_at.value_or(0)) return Refusal::KeyExpired;
	if (run.kind == Kind::OneShot && report.health) return Refusal::HealthNotExpected;
	return std::nullopt;
}

FinishDecision decide_finish(const Run& run, std::string_view outcome_hash, std::string_view current_epoch) {
	if (run.epoch != current_epoch) return {Refusal::StaleEpoch};
	if (run.outcome_hash) {
		if (*run.outcome_hash == outcome_hash) return {std::nullopt, true};
		return {Refusal::AlreadyFinished};
	}
	const bool late = run.state == RunState::Unknown && !run.resolved && !run.restored;
	if (!run.held() && !late) return {Refusal::RunOver};
	return {};
}

Settled settle(const Run& run, const Finish& finish) {
	if (finish.outcome == Outcome::Cancelled && run.cancel_requested && finish.cleanup == Cleanup::Clean) return {RunState::Cancelled, finish.reason};
	if (finish.outcome == Outcome::Cancelled && !run.cancel_requested) return {RunState::Failed, "cancelled_without_request"};
	if (finish.cleanup != Cleanup::Clean) return {RunState::Failed, finish.cleanup == Cleanup::Leftover ? "leftover_processes" : "cleanup_unknown"};
	if (finish.outcome == Outcome::Failed) return {RunState::Failed, finish.reason.value_or("product_failed")};
	if (!finish.product_started) return {RunState::Failed, "product_not_started"};
	if (run.kind == Kind::OneShot && finish.exit_code != 0) return {RunState::Failed, "exit_code"};
	if (run.kind == Kind::Service && run.last_health_ok != true) return {RunState::Failed, "health_not_ok"};
	return {RunState::Succeeded, std::nullopt};
}

ProductState observed_product(const Run& run, const Report& report) {
	if (run.kind == Kind::Service && report.product == ProductState::Ready && !(report.health && report.health->ok)) return ProductState::Degraded;
	return report.product;
}

} // namespace concordia::session_runs
