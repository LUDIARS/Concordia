// Domain: service-chain
#include "chain/runtime.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <utility>

namespace concordia::chain {

std::expected<std::unique_ptr<Runtime>, std::string> Runtime::start(const LinkConfig& config, lapilli::sqlite::Database db,
	std::function<void(const std::string&)> log, Settled settled) {
	ensure_operation_ledger_schema(db);
	auto out = std::make_unique<Runtime>(Started());
	ServiceLink::MakeOperations operations;
	if (config.delegation || config.remote) {
		operations = [&](const portus::ServiceTrust& trust) {
			const auto has_scope = [&trust](std::string_view service, std::string_view scope) { return trust.has_scope(service, scope); };
			std::vector<celeritas::Operation> taken;
			if (config.delegation) {
				out->delegations_ = std::make_unique<DelegationService>(DelegationServiceOptions{.has_scope = has_scope, .log = log});
				taken = out->delegations_->operations();
			}
			if (config.remote) {
				out->run_relay_ = std::make_unique<RunRelayService>(RunRelayService::Options{.has_scope = has_scope, .workers = config.workers, .serves = {}, .authority_open = [runtime = out.get()] { return runtime->authority_open(); }, .now_ms = shared::now_ms, .log = log});
				for (auto& operation : out->run_relay_->operations()) taken.push_back(std::move(operation));
			}
			return taken;
		};
	}
	auto link = ServiceLink::start(config, log, operations);
	if (!link) return std::unexpected(link.error());
	out->link_ = std::move(*link);
	if (config.actio) out->actio_ = std::make_shared<ActioLink>(SingleCaller(out->link_, kActioPeer, *config.actio));
	out->card_search_ = chain::card_search(SingleCaller(out->link_, kGeniusPeer, config.genius));
	if (config.memoria) out->memoria_.emplace(out->link_, kMemoriaPeer, *config.memoria);
	out->ledger_ = std::make_unique<OperationLedger>(std::move(db), shared::now_ms);
	out->ledger_->sweep();
	ServiceOperationsOptions options;
	options.tenant = config.tenant;
	options.project = config.project;
	out->operations_ = std::make_unique<ServiceOperations>(std::move(options),
		ServiceOperations::Deps{.peer = out->link_->peer(kExcubitorService, config.excubitor),
			.service_auth = [link = out->link_.get()] { return link->service_auth(kExcubitorService); },
			.auth_refused = [link = out->link_.get()] { link->forget_auth(kExcubitorService); },
			.ledger = out->ledger_.get(),
			.now_ms = shared::now_ms,
			.new_id = shared::random_uuid,
			.log = log});
	if (config.compute) {
		out->compute_ = std::make_unique<ComputeOperations>(ComputeOperationsOptions{},
			ComputeOperations::Deps{.peer = out->link_->peer(kExcubitorService, config.excubitor),
				.service_auth = [link = out->link_.get()] { return link->service_auth(kExcubitorService); },
				.auth_refused = [link = out->link_.get()] { link->forget_auth(kExcubitorService); },
				.single = [caller = SingleCaller(out->link_, kComputePeer, config.excubitor)](
							  std::uint16_t operation, const lapilli::Json& params, std::chrono::milliseconds wait) { return caller.call(operation, params, wait); },
				.ledger = out->ledger_.get(),
				.now_ms = shared::now_ms,
				.new_id = shared::random_uuid,
				.settled = std::move(settled.compute),
				.log = log});
	}
	if (!config.revisor) return out;
	out->revisor_ = std::make_unique<RevisorOperations>(RevisorOperationsOptions{},
		RevisorOperations::Deps{.peer = out->link_->peer(kRevisorService, *config.revisor),
			.service_auth = [link = out->link_.get()] { return link->service_auth(kRevisorService); },
			.auth_refused = [link = out->link_.get()] { link->forget_auth(kRevisorService); },
			.ledger = out->ledger_.get(),
			.now_ms = shared::now_ms,
			.new_id = shared::random_uuid,
			.settled = std::move(settled.revisor),
			.log = log});
	return out;
}

Runtime::~Runtime() { stop(); }

HttpFetch Runtime::memoria(std::string base, HttpFetch http) const { return memoria_ ? memoria_fetch(*memoria_, std::move(base), std::move(http)) : http; }

void Runtime::stop() {
	if (operations_) operations_->stop();
	if (revisor_) revisor_->stop();
	if (compute_) compute_->stop();
	if (link_) link_->stop();
	if (delegations_) delegations_->stop();
}

} // namespace concordia::chain
