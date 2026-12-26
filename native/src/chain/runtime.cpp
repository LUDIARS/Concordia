// Domain: service-chain
#include "chain/runtime.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <utility>

namespace concordia::chain {

std::expected<std::unique_ptr<Runtime>, std::string> Runtime::start(const LinkConfig& config, lapilli::sqlite::Database db,
	std::function<void(const std::string&)> log, pr::RevisorSettledHandler settled) {
	ensure_operation_ledger_schema(db);
	auto link = ServiceLink::start(config, log);
	if (!link) return std::unexpected(link.error());
	auto ledger = std::make_unique<OperationLedger>(std::move(db), shared::now_ms);
	ledger->sweep();
	auto out = std::make_unique<Runtime>(Started(), std::move(*link), std::move(ledger));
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
	if (!config.revisor) return out;
	out->revisor_ = std::make_unique<RevisorOperations>(RevisorOperationsOptions{},
		RevisorOperations::Deps{.peer = out->link_->peer(kRevisorService, *config.revisor),
			.service_auth = [link = out->link_.get()] { return link->service_auth(kRevisorService); },
			.auth_refused = [link = out->link_.get()] { link->forget_auth(kRevisorService); },
			.ledger = out->ledger_.get(),
			.now_ms = shared::now_ms,
			.new_id = shared::random_uuid,
			.settled = std::move(settled),
			.log = log});
	return out;
}

Runtime::Runtime(Started, std::unique_ptr<ServiceLink> link, std::unique_ptr<OperationLedger> ledger) : link_(std::move(link)), ledger_(std::move(ledger)) {}
Runtime::~Runtime() { stop(); }

void Runtime::stop() {
	if (operations_) operations_->stop();
	if (revisor_) revisor_->stop();
	link_->stop();
}

} // namespace concordia::chain
