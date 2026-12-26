// Domain: service-chain
// 試験の相手: 一度だけ答える操作を持つサービス (Actio・Genius)。本物の接続の上で答え、Concordia を Cernere の一覧と資格で確かめる。
#pragma once
#include "chain/json_bridge.hpp"
#include "fake_cernere.hpp"

#include <algorithm>
#include <atomic>
#include <expected>
#include <functional>

namespace concordia::test {

//Thread-safety: thread-safe。answer は open の前に入れる
class FakeService {
public:
	using Answered = std::expected<lapilli::Json, celeritas::Refusal>;
	struct Asked {
		std::uint16_t operation = 0;
		lapilli::Json params;
	};
	std::string own_key = new_key();
	std::string local_name = "cc-test-" + shared::random_uuid();
	std::function<Answered(const Asked& asked)> answer;

	FakeService(FakeCernere& cernere, std::string service, celeritas::ContractErrors errors)
		: service_(std::move(service)), errors_(errors), trust_(service_, {.service = chain::kCernereService, .keys = {fingerprint(cernere.own_key)}}), cernere_(cernere) {
		cernere.enroll(service_, own_key);
		cernere.allow(chain::kSelfService, service_);
	}
	~FakeService() { close(); }
	FakeService(const FakeService&) = delete;
	FakeService& operator=(const FakeService&) = delete;

	void open(const std::vector<std::uint16_t>& operations) {
		if (!trust_.replace(portus::parse_service_register(cernere_.register_of(service_)).value())) throw std::runtime_error("fake service: register");
		celeritas::NodeOptions options;
		options.service = service_;
		options.identity = identity_of(own_key);
		options.local_name = local_name;
		options.peer_check = [this](const celeritas::PeerKey& key) { return trust_.service_for_key(key.sha256); };
		options.verify = [this](const celeritas::Credentials& credentials) -> std::optional<celeritas::Caller> {
			if (refuse_auth_.exchange(false)) return std::nullopt;
			if (!trust_.accepts({credentials.service_auth, credentials.connected_service, credentials.connected_key})) return std::nullopt;
			return celeritas::Caller{.service = credentials.connected_service, .subject = {}};
		};
		for (const auto number : operations) {
			options.operations.push_back({.number = number,
				.contract_versions = {1},
				.errors = errors_,
				.handle = [this, number](celeritas::Request&& request, const celeritas::Reply& reply) { take({number, chain::from_portus(request.params)}, reply); },
				.runs_on = celeritas::RunsOn::Worker});
		}
		auto started = celeritas::Node::start(std::move(options));
		if (!started.node) throw std::runtime_error("fake service: " + started.detail);
		node_ = std::move(started.node);
	}
	void close() {
		if (node_) node_->stop();
		node_.reset();
	}
	//次の資格を一度だけ断る
	void refuse_auth_once() { refuse_auth_ = true; }
	[[nodiscard]] std::vector<Asked> asked() const {
		const std::lock_guard lock(mutex_);
		return asked_;
	}
	[[nodiscard]] std::int64_t count(std::uint16_t operation) const { return std::ranges::count(asked(), operation, &Asked::operation); }

private:
	void take(Asked asked, const celeritas::Reply& reply) {
		{
			const std::lock_guard lock(mutex_);
			asked_.push_back(asked);
		}
		const auto answered = answer(asked);
		if (!answered) {
			reply.refuse(answered.error());
			return;
		}
		auto bytes = portus::cbor_encode(chain::to_portus(*answered)).bytes;
		if (bytes) reply.finish(std::move(*bytes));
	}

	std::string service_;
	celeritas::ContractErrors errors_;
	portus::ServiceTrust trust_;
	FakeCernere& cernere_;
	std::atomic<bool> refuse_auth_{false};
	mutable std::mutex mutex_;
	std::vector<Asked> asked_;
	std::unique_ptr<celeritas::Node> node_;
};

} // namespace concordia::test
