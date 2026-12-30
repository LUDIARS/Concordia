// Domain: execution-worker
// @implements SPEC-CC-WORKER-STATE
#include "worker/reports.hpp"

#include "chain/json_bridge.hpp"
#include "chain/revisor_contract.hpp"
#include "chain/single_call.hpp"
#include "shared/iso_time.hpp"
#include "state_mirror/envelope.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <exception>
#include <utility>

namespace concordia::worker {

using lapilli::Json;
using state_mirror::ReportStep;

namespace {

constexpr std::int64_t kGeneration = 1;	//身元は接続の鍵で決まる。登録の世代は子に渡らない
constexpr std::chrono::milliseconds kRevisorWithin{15'000};	//state.wait が 10 秒待つ分より長く
constexpr std::chrono::milliseconds kSelfPause{5'000};
constexpr std::chrono::milliseconds kRevisorPause{1'000};	//変わるまで待つのは Revisor の側
constexpr std::chrono::milliseconds kLongestPause{60'000};

constexpr chain::SinglePeer kRevisorPeer{.service = chain::kRevisorService, .contract_version = chain::kRevisorVersion, .unauthenticated = chain::kRevisorUnauthenticated};

std::string new_epoch() { return lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(16)); }

} // namespace

AskRevisor revisor_reader(const std::shared_ptr<chain::ServiceLink>& link, const chain::PeerPlace& place) {
	return [caller = chain::SingleCaller(link, kRevisorPeer, place)](std::uint16_t operation, const Json& params) -> std::expected<Json, std::string> {
		const auto answer = caller.call(operation, params, kRevisorWithin);
		if (answer.body) return chain::from_portus(*answer.body);
		return std::unexpected(answer.refused ? "revisor refused (" + std::to_string(answer.refused->code) + ")" : std::string("revisor is not reachable"));
	};
}

state_mirror::PutState state_port(Control& control) {
	return [&control](const std::string& envelope) -> std::expected<Json, std::string> {
		const auto answer = control.put(chain::RelayCall::State, envelope);
		auto body = lapilli::json::try_parse(answer.body);
		const bool readable = body && body->is_object();
		if (answer.status == 200 && readable) return std::move(*body);
		const auto word = readable && body->contains("error") ? body->at("error") : Json();
		return std::unexpected(word.is_string() ? word.get<std::string>() : "status " + std::to_string(answer.status));
	};
}

std::vector<Json> SelfState::items() {
	const auto counts = parts_.store->counts();
	const auto until = parts_.capabilities->until();
	Json body{{"version", parts_.version}, {"route", parts_.control->route()}, {"settingsHash", parts_.settings_hash}, {"assignments", counts.running}, {"keptResults", counts.undelivered},
		{"capabilitiesUntil", until ? Json(shared::format_iso_ms(*until)) : Json(nullptr)}};
	if (body != body_) {
		body_ = std::move(body);
		revised_at_ = std::max(parts_.now_ms(), revised_at_ + 1);	//時計が戻っても、新しい物が古く見えないように
	}
	std::vector<Json> out{Json{{"subject", "worker/" + parts_.worker}, {"revision", shared::format_iso_ms(revised_at_)}, {"body", body_}}};
	for (auto& item : parts_.capabilities->items()) out.push_back(std::move(item));
	return out;
}

Reports::Reports(Options options)
	: log_(std::move(options.log)), self_(options.self),
	  list_({options.self.worker, options.self.worker, kGeneration}, state_mirror::kWorkerSource, {.items = [this] { return self_.items(); }, .control = state_port(*options.self.control), .now_ms = options.self.now_ms, .new_epoch = new_epoch}) {
	threads_.emplace_back([this](const std::stop_token& stop) { keep(stop, state_mirror::kWorkerSource, kSelfPause, [this] { return list_.step(); }, [this] { return list_.reason(); }); });
	if (!options.revisor) return;
	revisor_ = std::make_unique<state_mirror::RevisorReporter>(state_mirror::Reporter{options.self.worker, options.self.worker, kGeneration},
		state_mirror::RevisorReporter::Ports{.revisor = std::move(options.revisor), .control = state_port(*options.self.control), .now_ms = options.self.now_ms, .new_epoch = new_epoch});
	threads_.emplace_back([this](const std::stop_token& stop) { keep(stop, state_mirror::kRevisorSource, kRevisorPause, [this] { return revisor_->step(); }, [this] { return revisor_->reason(); }); });
}

Reports::~Reports() {
	for (auto& thread : threads_) thread.request_stop();
	threads_.clear();
}

void Reports::keep(const std::stop_token& stop, const char* source, std::chrono::milliseconds pause, const Step& step, const std::function<std::string()>& reason) {
	auto wait = pause;
	std::string trouble;	//同じ理由を繰り返し書かない
	while (!stop.stop_requested()) {
		std::string now;
		try {
			const auto done = step();
			if (done == ReportStep::SourceAway || done == ReportStep::ControlAway || done == ReportStep::Refused) now = reason().empty() ? "refused" : reason();
		} catch (const std::exception&) {
			now = "failed";	//控えを読めないなど。仕事の道は止めない
		}
		if (now != trouble && log_) log_(std::string("state report (") + source + "): " + (now.empty() ? "sent again" : now));
		trouble = now;
		wait = now.empty() ? pause : std::min(wait * 2, kLongestPause);
		std::unique_lock lock(mutex_);
		wake_.wait_for(lock, stop, wait, [] { return false; });
	}
}

} // namespace concordia::worker
