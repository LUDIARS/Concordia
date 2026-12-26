// Domain: service-chain
// 試験の相手: Revisor の local-pr.submit・review・merge。
#pragma once
#include "chain/revisor_contract.hpp"
#include "fake_chains.hpp"

namespace concordia::test {

class FakeRevisor final : public FakeChains {
public:
	FakeRevisor()
		: FakeChains({.service = chain::kRevisorService,
			  .version = chain::kRevisorVersion,
			  .errors = {.version_unsupported = chain::kRevisorVersionUnsupported, .unauthenticated = chain::kRevisorUnauthenticated, .busy = chain::kRevisorBusy,
				  .unavailable = chain::kRevisorInternal},
			  .entrances = {{chain::kLocalPrSubmit.number, "submit", chain::kLocalPrSubmit.timeout_ms}, {chain::kLocalPrReview.number, "review", chain::kLocalPrReview.timeout_ms},
				  {chain::kLocalPrMerge.number, "merge", chain::kLocalPrMerge.timeout_ms}}}) {}
};

} // namespace concordia::test
