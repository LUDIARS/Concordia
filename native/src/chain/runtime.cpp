// Domain: service-chain
#include "chain/runtime.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/http/client.hpp>

#include <utility>

namespace concordia::chain {

std::expected<std::unique_ptr<Runtime>, std::string> Runtime::start(const LinkConfig& config, lapilli::sqlite::Database db,
	std::function<void(const std::string&)> log) {
	ensure_operation_ledger_schema(db);
	auto link = ServiceLink::start(config, log);
	if (!link) return std::unexpected(link.error());
	auto credentials = config.credentials;
	credentials.audience = kExcubitorService;
	auto token = std::make_unique<ServiceToken>(std::move(credentials),
		[](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); }, shared::now_ms);
	auto ledger = std::make_unique<OperationLedger>(std::move(db), shared::now_ms);
	ledger->sweep();
	std::unique_ptr<Runtime> out(new Runtime(std::move(*link), std::move(token), std::move(ledger)));
	ServiceOperationsOptions options;
	options.tenant = config.tenant;
	options.project = config.project;
	out->operations_ = std::make_unique<ServiceOperations>(std::move(options),
		ServiceOperations::Deps{.peer = out->link_->excubitor(),
			.service_auth =
				[token = out->token_.get(), log] {
					auto value = token->get();
					if (value.empty() && log) log("chain: " + token->reason());
					return value;
				},
			.auth_refused = [token = out->token_.get()] { token->drop(); },
			.ledger = out->ledger_.get(),
			.now_ms = shared::now_ms,
			.new_id = shared::random_uuid,
			.log = log});
	return out;
}

Runtime::Runtime(std::unique_ptr<ServiceLink> link, std::unique_ptr<ServiceToken> token, std::unique_ptr<OperationLedger> ledger)
	: link_(std::move(link)), token_(std::move(token)), ledger_(std::move(ledger)) {}
Runtime::~Runtime() { stop(); }

void Runtime::stop() {
	if (operations_) operations_->stop();
	link_->stop();
}

} // namespace concordia::chain
